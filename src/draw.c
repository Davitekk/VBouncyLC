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

void draw_blit_rotated(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                       const rgba_image_t *img, float bx, float by, float dw, float dh, float angle)
{
    if (!fb || !img || !img->px || !img->w || !img->h || !w || !h) return;
    if (!(dw >= 1e-3f && dh >= 1e-3f) || !isfinite(dw) || !isfinite(dh)) return;
    if (!isfinite(bx) || !isfinite(by) || !isfinite(angle)) return;
    if (fabsf(bx) > 1e6f || fabsf(by) > 1e6f || dw > 1e6f || dh > 1e6f) return;

    float s = sinf(angle), c = cosf(angle);
    /* image right = (c, s); image up = (s, -c) in frame coordinates */
    float hw = dw * 0.5f;
    const float m = 0.5f;             /* edge fade: 1 px, centred on the rect edge */
    float xs[4], ys[4];
    for (int i = 0; i < 4; i++) {
        float lx = (i & 1) ? hw + m : -hw - m, ly = (i & 2) ? dh + m : -m;
        xs[i] = bx + lx * c + ly * s;
        ys[i] = by + lx * s - ly * c;
    }
    float minx = xs[0], maxx = xs[0], miny = ys[0], maxy = ys[0];
    for (int i = 1; i < 4; i++) {
        if (xs[i] < minx) minx = xs[i];
        if (xs[i] > maxx) maxx = xs[i];
        if (ys[i] < miny) miny = ys[i];
        if (ys[i] > maxy) maxy = ys[i];
    }
    if (maxx < 0.f || maxy < 0.f || minx >= (float)w || miny >= (float)h) return;
    int x0 = minx < 0.f ? 0 : (int)floorf(minx);
    int y0 = miny < 0.f ? 0 : (int)floorf(miny);
    int x1 = maxx >= (float)w ? (int)w - 1 : (int)floorf(maxx);
    int y1 = maxy >= (float)h ? (int)h - 1 : (int)floorf(maxy);

    int iw = (int)img->w, ih = (int)img->h;
    float ku = (float)iw / dw, kv = (float)ih / dh;
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            float dx = (float)x + 0.5f - bx, dy = (float)y + 0.5f - by;
            float lx = dx * c + dy * s;
            float ly = dx * s - dy * c;
            float cov;
            if (!(lx >= -hw - m && lx <= hw + m && ly >= -m && ly <= dh + m)) continue;
            cov = fminf(lx + hw + m, 1.f) * fminf(hw - lx + m, 1.f) * fminf(ly + m, 1.f) * fminf(dh - ly + m, 1.f);
            /* texel-centre coordinates */
            float u = (lx + hw) * ku - 0.5f, v = (dh - ly) * kv - 0.5f;
            int u0 = (int)floorf(u), v0 = (int)floorf(v);
            float fu = u - (float)u0, fv = v - (float)v0;
            float a = 0.f, r = 0.f, g = 0.f, b = 0.f;
            for (int j = 0; j < 4; j++) {
                int tx = u0 + (j & 1), ty = v0 + (j >> 1);
                tx = tx < 0 ? 0 : tx >= iw ? iw - 1 : tx;
                ty = ty < 0 ? 0 : ty >= ih ? ih - 1 : ty;
                float wt = ((j & 1) ? fu : 1.f - fu) * ((j & 2) ? fv : 1.f - fv);
                uint32_t p = img->px[(size_t)ty * img->w + tx];
                float pa = (float)(p >> 24) * wt * cov;
                a += pa;
                r += pa * (float)((p >> 16) & 0xff);
                g += pa * (float)((p >> 8) & 0xff);
                b += pa * (float)(p & 0xff);
            }
            if (a <= 0.f) continue;
            float inv = 1.f / 255.f;       /* premultiplied colour in 0..255 */
            float ia = 1.f - a * inv;
            uint32_t *d = &fb[(size_t)y * pitch + x];
            uint32_t o = *d;
            float orr = r * inv + (float)((o >> 16) & 0xff) * ia;
            float og = g * inv + (float)((o >> 8) & 0xff) * ia;
            float ob = b * inv + (float)(o & 0xff) * ia;
            unsigned R = (unsigned)(orr + 0.5f), G = (unsigned)(og + 0.5f), B = (unsigned)(ob + 0.5f);
            if (R > 255) R = 255;
            if (G > 255) G = 255;
            if (B > 255) B = 255;
            *d = (R << 16) | (G << 8) | B;
        }
    }
}

int image_crop_alpha(rgba_image_t *img)
{
    if (!img || !img->px || !img->w || !img->h) return -1;
    unsigned minx = img->w, miny = img->h, maxx = 0, maxy = 0;
    int any = 0;
    for (unsigned y = 0; y < img->h; y++)
        for (unsigned x = 0; x < img->w; x++)
            if ((img->px[(size_t)y * img->w + x] >> 24) >= 8) {
                any = 1;
                if (x < minx) minx = x;
                if (x > maxx) maxx = x;
                if (y < miny) miny = y;
                if (y > maxy) maxy = y;
            }
    if (!any) return -1;
    unsigned nw = maxx - minx + 1, nh = maxy - miny + 1;
    uint32_t *n = malloc((size_t)nw * nh * sizeof *n);
    if (!n) return -1;
    for (unsigned y = 0; y < nh; y++)
        for (unsigned x = 0; x < nw; x++)
            n[(size_t)y * nw + x] = img->px[(size_t)(y + miny) * img->w + x + minx];
    free(img->px);
    img->px = n; img->w = nw; img->h = nh;
    return 0;
}

int image_downscale_box(rgba_image_t *img, unsigned h)
{
    if (!img || !img->px || !img->w || !img->h || !h) return -1;
    if (img->h <= h) return 0;
    unsigned w = (unsigned)(((unsigned long long)img->w * h + img->h / 2) / img->h);
    if (w < 1) w = 1;
    uint32_t *n = malloc((size_t)w * h * sizeof *n);
    if (!n) return -1;
    for (unsigned y = 0; y < h; y++) {
        unsigned sy0 = (unsigned)((unsigned long long)y * img->h / h);
        unsigned sy1 = (unsigned)((unsigned long long)(y + 1) * img->h / h);
        if (sy1 <= sy0) sy1 = sy0 + 1;
        for (unsigned x = 0; x < w; x++) {
            unsigned sx0 = (unsigned)((unsigned long long)x * img->w / w);
            unsigned sx1 = (unsigned)((unsigned long long)(x + 1) * img->w / w);
            if (sx1 <= sx0) sx1 = sx0 + 1;
            unsigned long long A = 0, R = 0, G = 0, B = 0;
            for (unsigned sy = sy0; sy < sy1; sy++)
                for (unsigned sx = sx0; sx < sx1; sx++) {
                    uint32_t p = img->px[(size_t)sy * img->w + sx];
                    unsigned a = p >> 24;
                    A += a;
                    R += (unsigned long long)a * ((p >> 16) & 0xff);
                    G += (unsigned long long)a * ((p >> 8) & 0xff);
                    B += (unsigned long long)a * (p & 0xff);
                }
            unsigned long long cnt = (unsigned long long)(sy1 - sy0) * (sx1 - sx0);
            uint32_t o = 0;
            if (A) {
                unsigned a = (unsigned)((A + cnt / 2) / cnt);
                unsigned r = (unsigned)((R + A / 2) / A), g = (unsigned)((G + A / 2) / A), b = (unsigned)((B + A / 2) / A);
                o = ((uint32_t)a << 24) | (r << 16) | (g << 8) | b;
            }
            n[(size_t)y * w + x] = o;
        }
    }
    free(img->px);
    img->px = n; img->w = w; img->h = h;
    return 0;
}
