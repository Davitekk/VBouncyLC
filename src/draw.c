/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "draw.h"

#include <math.h>
#include <stdlib.h>

void draw_clear(uint32_t *fb, unsigned w, unsigned h, unsigned pitch, uint32_t rgb)
{
    for (unsigned y = 0; y < h; y++)
        for (unsigned x = 0; x < w; x++)
            fb[y * pitch + x] = rgb;
}

static uint32_t scale_rgb(uint32_t p, float k)
{
    unsigned r = (unsigned)(((p >> 16) & 0xff) * k + 0.5f);
    unsigned g = (unsigned)(((p >> 8) & 0xff) * k + 0.5f);
    unsigned b = (unsigned)((p & 0xff) * k + 0.5f);
    return (r << 16) | (g << 8) | b;
}

void draw_shadow(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                 int cx, int cy, int rx, int ry, float opacity)
{
    if (rx <= 0 || ry <= 0)
        return;
    for (int y = cy - ry; y <= cy + ry; y++) {
        if (y < 0 || y >= (int)h)
            continue;
        for (int x = cx - rx; x <= cx + rx; x++) {
            if (x < 0 || x >= (int)w)
                continue;
            float dx = (float)(x - cx) / rx, dy = (float)(y - cy) / ry;
            float d = sqrtf(dx * dx + dy * dy);
            if (d >= 1.f)
                continue;
            uint32_t *p = &fb[(unsigned)y * pitch + (unsigned)x];
            float k = 1.f - opacity * (1.f - d);
            if (!(k >= 0.f)) k = 0.f; /* also catches NaN */
            if (k > 1.f) k = 1.f;
            *p = scale_rgb(*p, k);
        }
    }
}

void draw_blit_scaled(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                      const rgba_image_t *img, int cx, int bottom_y, int dw, int dh)
{
    if (!img || !img->px || !img->w || !img->h || dw <= 0 || dh <= 0)
        return;
    int x0 = cx - dw / 2, y0 = bottom_y - dh;
    int xa = x0 < 0 ? 0 : x0, xb = x0 + dw > (int)w ? (int)w : x0 + dw;
    int ya = y0 < 0 ? 0 : y0, yb = y0 + dh > (int)h ? (int)h : y0 + dh;

    for (int y = ya; y < yb; y++) {
        unsigned sy = (unsigned)(((int64_t)(y - y0) * img->h) / dh);
        for (int x = xa; x < xb; x++) {
            unsigned sx = (unsigned)(((int64_t)(x - x0) * img->w) / dw);
            uint32_t s = img->px[sy * img->w + sx];
            unsigned a = s >> 24;
            if (!a)
                continue;
            uint32_t *d = &fb[(unsigned)y * pitch + (unsigned)x];
            uint32_t out = 0;
            for (int sh = 0; sh <= 16; sh += 8) {
                unsigned sc = (s >> sh) & 0xff, dc = (*d >> sh) & 0xff;
                out |= ((sc * a + dc * (255 - a) + 127) / 255) << sh;
            }
            *d = out;
        }
    }
}

#define ORANGE    0xFFFF8800u
#define DARK_BASE 0xFFB05000u
#define WHITE     0xFFFFFFFFu

int draw_fallback_cone(rgba_image_t *out, unsigned size)
{
    out->w = out->h = size;
    out->px = calloc((size_t)size * size, sizeof(uint32_t));
    if (!out->px)
        return -1;

    float base_top = size * 0.88f;           /* base occupies bottom 12% */
    float cx = size * 0.5f;
    for (unsigned y = 0; y < size; y++) {
        for (unsigned x = 0; x < size; x++) {
            float fy = y + 0.5f, fx = x + 0.5f;
            if (fy >= base_top) {
                if (fabsf(fx - cx) <= size * 0.46f)
                    out->px[y * size + x] = DARK_BASE;
                continue;
            }
            float t = fy / base_top;         /* 0 at tip, 1 at body bottom */
            float half = size * (0.04f + 0.38f * t);
            if (fabsf(fx - cx) > half)
                continue;
            int band = (t >= 0.30f && t < 0.40f) || (t >= 0.55f && t < 0.65f);
            out->px[y * size + x] = band ? WHITE : ORANGE;
        }
    }
    return 0;
}
