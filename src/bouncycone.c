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

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "bounce.h"
#include "dance.h"
#include "draw.h"
#include "tempo.h"

#ifdef _WIN32
# include <windows.h>
# define BC_ICON_URL "vlc.exe" /* only for messages: read from its icon resource */
#endif
#ifndef BC_ICON_URL
# define BC_ICON_URL "file:///usr/share/icons/hicolor/256x256/apps/vlc.png"
#endif

#define BC_W BC_FRAME_W
#define BC_H BC_FRAME_H
#define BC_BG 0x000000
#define BC_BLUR_MAX 12  /* most cone copies averaged into one blurred frame */
#define BC_SHUTTER  (1.0 / 120) /* blur length at strength 1, s: half a frame at 60 fps */
#define BC_HIST     128 /* pose history for blur, one entry per ms (>= 4 x BC_SHUTTER) */
#define BC_HIST_DT  0.001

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
    add_float_with_range("bouncycone-intensity", 1.0, 0.25, 10.0,
                         N_("Bounce intensity"),
                         N_("How high the cone hops and how wide it dances"), false)
    add_integer_with_range("bouncycone-size", 100, 50, 200,
                           N_("Cone size (%)"),
                           N_("Cone size relative to VLC's own centred cone"), false)
    add_float_with_range("bouncycone-jelly", 1.0, 0.0, 4.0,
                         N_("Jelly Physics Amplifier"),
                         N_("How squishy the cone is: 1 is normal, 0 is rigid, higher squashes "
                            "and stretches more and wobbles longer after each landing"), false)
    add_bool("bouncycone-dance", false, N_("V Bounce"),
             N_("Hop in a V between the centre and both sides instead of bouncing in place"),
             false)
    add_bool("bouncycone-mix", false, N_("Mix bounce and V Bounce"),
             N_("Switch at random between bouncing in place and the V Bounce, "
                "every 4 beats"), false)
    add_integer_with_range("bouncycone-fps", 60, 24, 120,
                           N_("Frame rate"),
                           N_("Frames per second. VLC 3 often cannot show more than about "
                              "60: above that it skips frames and the bounce looks choppier. "
                              "Motion blur makes 60 look smoother instead"), false)
    add_bool("bouncycone-rgb", false, N_("RGB cone"),
             N_("Cycle the cone's colour through the rainbow"), false)
    add_float_with_range("bouncycone-rgb-speed", 1.0, 0.1, 10.0,
                         N_("RGB speed"),
                         N_("How fast the colours change: 1 goes round the rainbow every "
                            "4 seconds, 2 twice as fast"), false)
    add_bool("bouncycone-blur", false, N_("Motion blur"),
             N_("Blur the cone along its motion, like a camera"), false)
    add_float_with_range("bouncycone-tempo-every", 2.0, 0.1, 60.0,
                         N_("Tempo check interval (s)"),
                         N_("How often, in seconds of music, the song's tempo is checked "
                            "again. Shorter follows tempo changes sooner; longer keeps the "
                            "beat steadier. Each check looks at the last 10 s of music"), false)
    add_bool("bouncycone-tempo-song", false, N_("Use the song's main tempo"),
             N_("Bounce to the tempo the song has had most so far, instead of the "
                "latest one: short sections at another tempo don't change it. It "
                "settles in the first 10-20 s, since the song is only heard as it plays"),
             false)
    add_float_with_range("bouncycone-blur-strength", 1.0, 0.25, 4.0,
                         N_("Motion blur strength"),
                         N_("How long a trail the blur leaves: 1 is half a frame at 60 fps, "
                            "4 is two frames"), false)
vlc_module_end()

struct filter_sys_t {
    vout_thread_t  *p_vout;
    block_fifo_t   *fifo;
    vlc_thread_t    thread;
    rgba_image_t    img;       /* cone at twice its drawn height */
    rgba_image_t    img_half;  /* box-downscaled to half that, for strong squash */
    beat_detector_t beat;
    tempo_t        *tempo;
    dance_t        *dance;
    double          last_det_beat; /* audio time of the last detector beat, s */
    float           logged_bpm;    /* last tempo written to the log */
    unsigned        channels;
    unsigned        rate;
    uint64_t        audio_pos;   /* audio frames processed */
    uint64_t        next_vframe; /* index of the next video frame to draw */
    unsigned        fps;
    bool            blur;
    double          shutter;     /* blur length, s */
    bool            rgb;
    float           rgb_speed;   /* rainbow turns per 4 s */
    struct { double t; dance_pose_t p; } hist[BC_HIST]; /* poses, oldest first in ring */
    unsigned        hist_head, hist_n;
    atomic_bool     seeked;      /* set by Flush, taken by the worker */
};

#ifdef _WIN32
/* Windows VLC installs no cone PNG, but vlc.exe's icon holds a 256 px PNG of
 * it. Returns those bytes in a block, or NULL. */
#pragma pack(push, 2)
typedef struct { BYTE w, h, colors, reserved; WORD planes, bpp; DWORD size; WORD id; } grp_entry_t;
typedef struct { WORD reserved, type, count; grp_entry_t e[1]; } grp_dir_t;
#pragma pack(pop)

static BOOL CALLBACK first_group(HMODULE m, LPCWSTR type, LPWSTR name, LONG_PTR out)
{
    (void)m; (void)type;
    *(LPWSTR *)out = name; /* an integer id or a string owned by the module */
    return FALSE;
}

static block_t *icon_png_from(HMODULE m)
{
    LPWSTR name = NULL;
    EnumResourceNamesW(m, MAKEINTRESOURCEW(14) /* RT_GROUP_ICON */, first_group, (LONG_PTR)&name);
    if (!name)
        return NULL;
    HRSRC hg = FindResourceW(m, name, MAKEINTRESOURCEW(14));
    const grp_dir_t *g = hg ? LockResource(LoadResource(m, hg)) : NULL;
    if (!g || SizeofResource(m, hg) < 6 + 14u * g->count)
        return NULL;
    int best = -1;
    unsigned best_w = 0;
    for (int i = 0; i < g->count; i++) {
        unsigned w = g->e[i].w ? g->e[i].w : 256;
        if (w > best_w) { best_w = w; best = i; }
    }
    if (best < 0)
        return NULL;
    HRSRC hi = FindResourceW(m, MAKEINTRESOURCEW(g->e[best].id), MAKEINTRESOURCEW(3) /* RT_ICON */);
    const uint8_t *data = hi ? LockResource(LoadResource(m, hi)) : NULL;
    DWORD size = hi ? SizeofResource(m, hi) : 0;
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    if (!data || size < 8 || memcmp(data, sig, 8) != 0)
        return NULL; /* an old-style bitmap icon: not handled */
    block_t *b = block_Alloc(size);
    if (b)
        memcpy(b->p_buffer, data, size);
    return b;
}

static block_t *vlc_icon_png(void)
{
    /* The running program is normally vlc.exe ... */
    block_t *b = icon_png_from(GetModuleHandleW(NULL));
    if (b)
        return b;
    /* ... otherwise look for vlc.exe two folders above this plugin
     * (<VLC>\plugins\visualization\libbouncycone_plugin.dll). */
    HMODULE self;
    WCHAR path[MAX_PATH + 16];
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                            | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)vlc_icon_png, &self))
        return NULL;
    DWORD n = GetModuleFileNameW(self, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return NULL;
    for (int up = 0; up < 3; up++) {
        WCHAR *slash = wcsrchr(path, L'\\');
        if (!slash)
            return NULL;
        *slash = 0;
    }
    wcscat(path, L"\\vlc.exe");
    HMODULE exe = LoadLibraryExW(path, NULL, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!exe)
        return NULL;
    b = icon_png_from(exe);
    FreeLibrary(exe);
    return b;
}
#endif

static int load_icon(filter_t *p_filter, rgba_image_t *img)
{
    image_handler_t *ih = image_HandlerCreate(p_filter);
    if (!ih)
        return -1;

    video_format_t fmt_in, fmt_out;
    video_format_Init(&fmt_in, 0);
    video_format_Init(&fmt_out, VLC_CODEC_RGBA);
#ifdef _WIN32
    picture_t *pic = NULL;
    block_t *png = vlc_icon_png();
    if (png) {
        fmt_in.i_chroma = VLC_CODEC_PNG;
        pic = image_Read(ih, png, &fmt_in, &fmt_out); /* takes the block */
    }
#else
    picture_t *pic = image_ReadUrl(ih, BC_ICON_URL, &fmt_in, &fmt_out);
#endif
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

/* Bilinear taps alias when shrinking more than ~3x (a strong squash of the
 * 2H image): draw from the half-height copy then. */
static const rgba_image_t *pick_img(const filter_sys_t *sys, float h)
{
    return h < (float)sys->img.h / 3.f ? &sys->img_half : &sys->img;
}

static void hist_push(filter_sys_t *sys, double t, dance_pose_t p)
{
    unsigned i = (sys->hist_head + sys->hist_n) % BC_HIST;
    if (sys->hist_n == BC_HIST)
        sys->hist_head = (sys->hist_head + 1) % BC_HIST;
    else
        sys->hist_n++;
    sys->hist[i].t = t;
    sys->hist[i].p = p;
}

/* Advance the dance to t, keeping a pose every ms over the last shutter time
 * (the dance only moves forward, so the blur reads its past from here). */
static dance_pose_t sample_poses(filter_sys_t *sys, double t)
{
    double from = t - sys->shutter - BC_HIST_DT;
    if (sys->hist_n) {
        double last = sys->hist[(sys->hist_head + sys->hist_n - 1) % BC_HIST].t;
        if (last + BC_HIST_DT > from)
            from = last + BC_HIST_DT;
    }
    for (double u = from; u < t; u += BC_HIST_DT)
        hist_push(sys, u, dance_pose(sys->dance, u));
    dance_pose_t p = dance_pose(sys->dance, t);
    hist_push(sys, t, p);
    return p;
}

/* Pose at time u, linear between history entries (the oldest one before it). */
static dance_pose_t pose_at(const filter_sys_t *sys, double u)
{
    unsigned k = sys->hist_n;
    while (k > 1 && sys->hist[(sys->hist_head + k - 2) % BC_HIST].t > u)
        k--;
    const dance_pose_t *b = &sys->hist[(sys->hist_head + k - 1) % BC_HIST].p;
    if (k < 2)
        return *b;
    double tb = sys->hist[(sys->hist_head + k - 1) % BC_HIST].t;
    double ta = sys->hist[(sys->hist_head + k - 2) % BC_HIST].t;
    const dance_pose_t *a = &sys->hist[(sys->hist_head + k - 2) % BC_HIST].p;
    float f = tb > ta ? (float)((u - ta) / (tb - ta)) : 1.f;
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    return (dance_pose_t){ a->x + (b->x - a->x) * f, a->y + (b->y - a->y) * f,
                           a->w + (b->w - a->w) * f, a->h + (b->h - a->h) * f,
                           a->angle + (b->angle - a->angle) * f };
}

static void render(filter_sys_t *sys, mtime_t date, double t)
{
    picture_t *pic = vout_GetPicture(sys->p_vout);
    if (!pic)
        return;

    uint32_t *fb = (uint32_t *)pic->p[0].p_pixels;
    unsigned pitch = pic->p[0].i_pitch / 4;

    draw_clear(fb, BC_W, BC_H, pitch, BC_BG);
    dance_pose_t p = sys->blur ? sample_poses(sys, t) : dance_pose(sys->dance, t);
    dance_pose_t p0 = sys->blur ? pose_at(sys, t - sys->shutter) : p;

    float cm_buf[9], *cm = NULL;
    if (sys->rgb) {
        double turns = t * sys->rgb_speed / 4.0;
        draw_hue_matrix((float)(turns - floor(turns)), cm_buf);
        cm = cm_buf;
    }

    /* One copy per ~2 px of motion over the shutter time: none at rest. */
    int n = 1;
    if (sys->blur) {
        float m = fmaxf(fmaxf(fabsf(p.x - p0.x), fabsf(p.y - p0.y)),
                        fmaxf(fabsf(p.h - p0.h), fabsf(p.w - p0.w)));
        m = fmaxf(m, fabsf(p.angle - p0.angle) * fmaxf(p.h, p0.h));
        n = (int)ceilf(m / 2.f);
        n = n < 1 ? 1 : n > BC_BLUR_MAX ? BC_BLUR_MAX : n;
    }
    if (n > 1) {
        blit_pose_t poses[BC_BLUR_MAX];
        const rgba_image_t *imgs[BC_BLUR_MAX];
        for (int i = 0; i < n; i++) {
            dance_pose_t d = pose_at(sys, t - sys->shutter * (n - 1 - i) / (n - 1));
            poses[i] = (blit_pose_t){ d.x, d.y, d.w, d.h, d.angle };
            imgs[i] = pick_img(sys, d.h);
        }
        if (draw_blit_blur(fb, BC_W, BC_H, pitch, imgs, poses, n, cm) != 0)
            n = 1; /* no memory: draw it sharp */
    }
    if (n == 1)
        draw_blit_rotated_cm(fb, BC_W, BC_H, pitch, pick_img(sys, p.h), p.x, p.y, p.w, p.h,
                             p.angle, cm);

    pic->date = date;
    vout_PutPicture(sys->p_vout, pic);
}

/* Feed one completed detector window to the tempo tracker and the dance.
 * now = audio time at the end of that window, s. */
static void on_window(filter_t *p_filter, double now)
{
    filter_sys_t *sys = p_filter->p_sys;
    double bt;
    int beat = tempo_push(sys->tempo, sys->beat.last_energy, sys->beat.last_kick, now, &bt);
    float bpm = tempo_bpm(sys->tempo);

    if (bpm > 0) {
        if (beat)
            dance_beat(sys->dance, bt, 60.0 / bpm);
        if (fabsf(bpm - sys->logged_bpm) >= 0.5f) {
            msg_Dbg(p_filter, "tempo %.1f BPM", bpm);
            sys->logged_bpm = bpm;
        }
    } else if (sys->logged_bpm != 0) {
        msg_Dbg(p_filter, "tempo lost, no steady beat");
        sys->logged_bpm = 0;
    }
    if (bpm == 0 && sys->beat.last_kick && tempo_warming_up(sys->tempo)) {
        /* No tempo yet, still warming up: hop on the detector's own beats.
         * Sound that never yields a tempo (speech, noise) leaves the cone at rest. */
        double gap = now - sys->last_det_beat; /* +inf on the first one */
        if (gap < 0.25) gap = 0.25;
        if (gap > 0.8) gap = 0.8;
        dance_beat(sys->dance, now, gap);
        sys->last_det_beat = now;
    }
}

static void *Thread(void *data)
{
    filter_t *p_filter = data;
    filter_sys_t *sys = p_filter->p_sys;

    for (;;) {
        block_t *block = block_FifoGet(sys->fifo); /* cancellation point */
        int canc = vlc_savecancel();
        if (atomic_exchange(&sys->seeked, false))
            tempo_seek(sys->tempo); /* keep the tempo, find the beat again */

        /* Video frames are paced by audio time: frame k is drawn once
         * k/30 s of audio has gone through, whatever the sample rate or
         * block size. Chunks also stay within one analysis window, so each
         * completes at most one window for the tempo tracker. */
        const float *samples = (const float *)block->p_buffer;
        unsigned total = block->i_nb_samples;
        for (unsigned off = 0; off < total; ) {
            uint64_t frame_at = sys->next_vframe * sys->rate / sys->fps;
            unsigned n = total - off;
            if (frame_at > sys->audio_pos && frame_at - sys->audio_pos < n)
                n = (unsigned)(frame_at - sys->audio_pos);
            if (n > sys->beat.window)
                n = sys->beat.window;

            unsigned windows = sys->beat.windows;
            beat_feed(&sys->beat, samples + (size_t)off * sys->channels,
                      n, sys->channels);
            off += n;
            sys->audio_pos += n;
            /* The window ended beat.count frames before the end of this chunk. */
            if (sys->beat.windows != windows)
                on_window(p_filter, (double)(sys->audio_pos - sys->beat.count)
                                    / sys->rate);

            if (sys->audio_pos >= frame_at) {
                sys->next_vframe++;
                render(sys, block->i_pts + (mtime_t)off * CLOCK_FREQ / sys->rate,
                       (double)sys->audio_pos / sys->rate);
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

/* After a seek, drop blocks still queued with pre-seek dates and tell the
 * worker the beat phase is gone. */
static void Flush(filter_t *p_filter)
{
    block_FifoEmpty(p_filter->p_sys->fifo);
    atomic_store(&p_filter->p_sys->seeked, true);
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

    if (load_icon(p_filter, &sys->img) != 0 || image_crop_alpha(&sys->img) != 0) {
        msg_Warn(p_filter, "cannot load %s, drawing a cone instead", BC_ICON_URL);
        free(sys->img.px);
        sys->img.px = NULL;
        if (draw_fallback_cone(&sys->img, 256) != 0)
            goto error_img;
        if (image_crop_alpha(&sys->img) != 0)
            goto error_img;
    }

    /* Settings are read once per track (the filter is rebuilt for each). */
    float intensity = var_InheritFloat(p_filter, "bouncycone-intensity");
    if (!(intensity >= 0.25f)) intensity = 0.25f; /* also catches NaN */
    if (intensity > 10.f) intensity = 10.f;
    int64_t size = var_InheritInteger(p_filter, "bouncycone-size");
    if (size < 50) size = 50;
    if (size > 200) size = 200;
    bool mix = var_InheritBool(p_filter, "bouncycone-mix");
    bool dance = mix || var_InheritBool(p_filter, "bouncycone-dance");
    int64_t fps = var_InheritInteger(p_filter, "bouncycone-fps");
    sys->fps = fps < 24 ? 24 : fps > 120 ? 120 : (unsigned)fps;
    sys->blur = var_InheritBool(p_filter, "bouncycone-blur");
    float strength = var_InheritFloat(p_filter, "bouncycone-blur-strength");
    if (!(strength >= 0.25f)) strength = 0.25f; /* also catches NaN */
    if (strength > 4.f) strength = 4.f;
    sys->shutter = strength * BC_SHUTTER;
    sys->rgb = var_InheritBool(p_filter, "bouncycone-rgb");
    sys->rgb_speed = var_InheritFloat(p_filter, "bouncycone-rgb-speed");
    if (!(sys->rgb_speed >= 0.1f)) sys->rgb_speed = 0.1f; /* also catches NaN */
    if (sys->rgb_speed > 10.f) sys->rgb_speed = 10.f;

    dance_layout_t layout = dance_layout((float)sys->img.w / (float)sys->img.h,
                                         (int)size, intensity, dance,
                                         var_InheritFloat(p_filter, "bouncycone-jelly"));
    if (image_downscale_box(&sys->img, (unsigned)ceilf(2.f * layout.cone_h)) != 0)
        goto error_img;
    sys->img_half = sys->img;
    sys->img_half.px = malloc(sizeof(uint32_t) * sys->img.w * sys->img.h);
    if (!sys->img_half.px)
        goto error_img;
    memcpy(sys->img_half.px, sys->img.px, sizeof(uint32_t) * sys->img.w * sys->img.h);
    if (image_downscale_box(&sys->img_half, (sys->img.h + 1) / 2) != 0)
        goto error_img;

    beat_init(&sys->beat, sys->rate);
    sys->tempo = tempo_new((float)sys->beat.window / (float)sys->rate);
    tempo_set_interval(sys->tempo, var_InheritFloat(p_filter, "bouncycone-tempo-every"));
    tempo_set_song_mode(sys->tempo, var_InheritBool(p_filter, "bouncycone-tempo-song"));
    sys->dance = dance_new(&layout);
    if (sys->dance)
        dance_set_mix(sys->dance, mix, (unsigned)mdate() | 1u);
    if (!sys->tempo || !sys->dance)
        goto error_img;
    sys->last_det_beat = -INFINITY;
    sys->logged_bpm = 0;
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
    dance_free(sys->dance);
    tempo_free(sys->tempo);
    free(sys->img.px);
    free(sys->img_half.px);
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
    dance_free(sys->dance);
    tempo_free(sys->tempo);
    free(sys->img.px);
    free(sys->img_half.px);
    free(sys);
}
