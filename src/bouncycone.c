/*
 * Bouncy Cone: a VLC 3 visualization where the VLC cone bounces to the beat.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <vlc_common.h>
/* Out-of-tree builds don't get VLC's gettext macros. */
#ifndef N_
# define N_(str) (str)
#endif
#include <vlc_plugin.h>
#include <vlc_filter.h>
#include <vlc_aout.h>
#include <vlc_vout.h>
#include <vlc_block.h>
#include <vlc_image.h>
#include <vlc_url.h>

#include <stdlib.h>

#include "bounce.h"
#include "draw.h"

#ifndef BC_ICON_URL
# define BC_ICON_URL "file:///usr/share/icons/hicolor/256x256/apps/vlc.png"
#endif

#define BC_W 640
#define BC_H 480
#define BC_BG 0x101820
#define BC_FPS 30

static int  Open(vlc_object_t *);
static void Close(vlc_object_t *);

vlc_module_begin()
    set_shortname(N_("Bouncy Cone"))
    set_description(N_("Bouncy Cone visualization"))
    set_category(CAT_AUDIO)
    set_subcategory(SUBCAT_AUDIO_VISUAL)
    set_capability("visualization", 0)
    set_callbacks(Open, Close)
    add_shortcut("bouncycone")
vlc_module_end()

struct filter_sys_t {
    vout_thread_t  *p_vout;
    block_fifo_t   *fifo;
    vlc_thread_t    thread;
    rgba_image_t    img;
    beat_detector_t beat;
    cone_phys_t     phys;
    unsigned        channels;
    unsigned        rate;
    uint64_t        audio_pos;   /* audio frames processed */
    uint64_t        next_vframe; /* index of the next video frame to draw */
};

static int load_icon(filter_t *p_filter, rgba_image_t *img)
{
    image_handler_t *ih = image_HandlerCreate(p_filter);
    if (!ih)
        return -1;

    video_format_t fmt_in, fmt_out;
    video_format_Init(&fmt_in, 0);
    video_format_Init(&fmt_out, VLC_CODEC_RGBA);
    picture_t *pic = image_ReadUrl(ih, BC_ICON_URL, &fmt_in, &fmt_out);
    video_format_Clean(&fmt_in);

    int ret = -1;
    if (pic) {
        unsigned w = pic->format.i_visible_width;
        unsigned h = pic->format.i_visible_height;
        if (pic->format.i_chroma == VLC_CODEC_RGBA && w > 0 && h > 0
         && (unsigned)pic->p[0].i_visible_pitch >= w * 4
         && (unsigned)pic->p[0].i_visible_lines >= h) {
            img->px = malloc(sizeof(uint32_t) * w * h);
            if (img->px) {
                img->w = w;
                img->h = h;
                for (unsigned y = 0; y < h; y++) {
                    const uint8_t *row = pic->p[0].p_pixels
                                       + (size_t)y * pic->p[0].i_pitch;
                    for (unsigned x = 0; x < w; x++) {
                        const uint8_t *s = row + 4 * x; /* R G B A */
                        img->px[(size_t)y * w + x] = ((uint32_t)s[3] << 24)
                            | ((uint32_t)s[0] << 16) | ((uint32_t)s[1] << 8) | s[2];
                    }
                }
                ret = 0;
            }
        }
        picture_Release(pic);
    }
    video_format_Clean(&fmt_out);
    image_HandlerDelete(ih);
    return ret;
}

static void render(filter_sys_t *sys, mtime_t date)
{
    picture_t *pic = vout_GetPicture(sys->p_vout);
    if (!pic)
        return;

    uint32_t *fb = (uint32_t *)pic->p[0].p_pixels;
    unsigned pitch = pic->p[0].i_pitch / 4;
    const cone_phys_t *p = &sys->phys;

    draw_clear(fb, BC_W, BC_H, pitch, BC_BG);

    float k = 1.f - p->y / 400.f;
    if (k < 0.3f) k = 0.3f;
    float aspect = (float)sys->img.w / (float)sys->img.h;
    int dh = (int)(BC_CONE_H * p->squash);
    int dw = (int)(BC_CONE_H * aspect / p->squash);
    draw_shadow(fb, BC_W, BC_H, pitch, BC_W / 2, BC_FLOOR_Y,
                (int)(dw * 0.55f * k), (int)(18 * k), 0.6f * k);
    draw_blit_scaled(fb, BC_W, BC_H, pitch, &sys->img,
                     BC_W / 2, BC_FLOOR_Y - (int)p->y, dw, dh);

    pic->date = date;
    vout_PutPicture(sys->p_vout, pic);
}

static void *Thread(void *data)
{
    filter_t *p_filter = data;
    filter_sys_t *sys = p_filter->p_sys;

    for (;;) {
        block_t *block = block_FifoGet(sys->fifo); /* cancellation point */
        int canc = vlc_savecancel();

        /* Video frames are paced by audio time: frame k is drawn once
         * k/30 s of audio has gone through, whatever the sample rate or
         * block size. Chunks also stay within one analysis window so the
         * physics steps no coarser than it is tuned for. */
        const float *samples = (const float *)block->p_buffer;
        unsigned total = block->i_nb_samples;
        for (unsigned off = 0; off < total; ) {
            uint64_t frame_at = sys->next_vframe * sys->rate / BC_FPS;
            unsigned n = total - off;
            if (frame_at > sys->audio_pos && frame_at - sys->audio_pos < n)
                n = (unsigned)(frame_at - sys->audio_pos);
            if (n > sys->beat.window)
                n = sys->beat.window;

            float strength = beat_feed(&sys->beat,
                                       samples + (size_t)off * sys->channels,
                                       n, sys->channels);
            if (strength > 0)
                phys_kick(&sys->phys, strength);
            phys_step(&sys->phys, (float)n / (float)sys->rate);
            off += n;
            sys->audio_pos += n;

            if (sys->audio_pos >= frame_at) {
                sys->next_vframe++;
                render(sys, block->i_pts + (mtime_t)off * CLOCK_FREQ / sys->rate);
            }
        }

        block_Release(block);
        vlc_restorecancel(canc);
    }
    vlc_assert_unreachable();
}

static block_t *DoWork(filter_t *p_filter, block_t *in)
{
    block_t *dup = block_Duplicate(in);
    if (dup)
        block_FifoPut(p_filter->p_sys->fifo, dup);
    return in;
}

/* After a seek, drop blocks still queued with pre-seek dates. */
static void Flush(filter_t *p_filter)
{
    block_FifoEmpty(p_filter->p_sys->fifo);
}

static int Open(vlc_object_t *obj)
{
    filter_t *p_filter = (filter_t *)obj;

    filter_sys_t *sys = calloc(1, sizeof(*sys));
    if (!sys)
        return VLC_ENOMEM;

    p_filter->fmt_in.audio.i_format = VLC_CODEC_FL32;
    aout_FormatPrepare(&p_filter->fmt_in.audio);
    p_filter->fmt_out.audio = p_filter->fmt_in.audio;

    sys->channels = aout_FormatNbChannels(&p_filter->fmt_in.audio);
    sys->rate = p_filter->fmt_in.audio.i_rate ? p_filter->fmt_in.audio.i_rate : 44100;
    if (sys->channels == 0)
        goto error;

    video_format_t fmt;
    video_format_Init(&fmt, VLC_CODEC_RGB32);
    fmt.i_width = fmt.i_visible_width = BC_W;
    fmt.i_height = fmt.i_visible_height = BC_H;
    fmt.i_sar_num = fmt.i_sar_den = 1;
    fmt.i_rmask = 0xff0000;
    fmt.i_gmask = 0x00ff00;
    fmt.i_bmask = 0x0000ff;

    sys->p_vout = aout_filter_RequestVout(p_filter, NULL, &fmt);
    if (!sys->p_vout) {
        msg_Err(p_filter, "no suitable vout module");
        goto error;
    }

    if (load_icon(p_filter, &sys->img) != 0) {
        msg_Warn(p_filter, "cannot load %s, drawing a cone instead", BC_ICON_URL);
        if (draw_fallback_cone(&sys->img, 256) != 0)
            goto error_vout;
    }

    beat_init(&sys->beat, sys->rate);
    phys_init(&sys->phys);
    sys->audio_pos = 0;
    sys->next_vframe = 0; /* frame 0 is drawn after the first chunk */

    sys->fifo = block_FifoNew();
    if (!sys->fifo)
        goto error_img;

    p_filter->p_sys = sys;
    if (vlc_clone(&sys->thread, Thread, p_filter, VLC_THREAD_PRIORITY_LOW)) {
        block_FifoRelease(sys->fifo);
        goto error_img;
    }

    p_filter->pf_audio_filter = DoWork;
    p_filter->pf_flush = Flush;
    return VLC_SUCCESS;

error_img:
    free(sys->img.px);
error_vout:
    aout_filter_RequestVout(p_filter, sys->p_vout, NULL);
error:
    p_filter->p_sys = NULL;
    free(sys);
    return VLC_EGENERIC;
}

static void Close(vlc_object_t *obj)
{
    filter_t *p_filter = (filter_t *)obj;
    filter_sys_t *sys = p_filter->p_sys;

    vlc_cancel(sys->thread);
    vlc_join(sys->thread, NULL);
    block_FifoRelease(sys->fifo);
    aout_filter_RequestVout(p_filter, sys->p_vout, NULL);
    free(sys->img.px);
    free(sys);
}
