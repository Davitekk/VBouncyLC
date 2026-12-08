/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "draw.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>

void draw_clear(uint32_t *fb, unsigned w, unsigned h, unsigned pitch, uint32_t rgb)
{
    for (unsigned y = 0; y < h; y++)
        for (unsigned x = 0; x < w; x++)
            fb[y * pitch + x] = rgb;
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

/* Pixel box of a blit (with its 1 px edge fade), clipped to the frame. 0 if
 * nothing of it lands in the frame or the arguments are unusable. */
static int blit_box(unsigned w, unsigned h, const rgba_image_t *img,
                    float bx, float by, float dw, float dh, float angle, int box[4])
{
    if (!img || !img->px || !img->w || !img->h || !w || !h) return 0;
    if (!(dw >= 1e-3f && dh >= 1e-3f) || !isfinite(dw) || !isfinite(dh)) return 0;
    if (!isfinite(bx) || !isfinite(by) || !isfinite(angle)) return 0;
    if (fabsf(bx) > 1e6f || fabsf(by) > 1e6f || dw > 1e6f || dh > 1e6f) return 0;

    float s = sinf(angle), c = cosf(angle);
    float hw = dw * 0.5f;
    const float m = 0.5f;
    float minx = 1e30f, maxx = -1e30f, miny = 1e30f, maxy = -1e30f;
    for (int i = 0; i < 4; i++) {
        float lx = (i & 1) ? hw + m : -hw - m, ly = (i & 2) ? dh + m : -m;
        float x = bx + lx * c + ly * s, y = by + lx * s - ly * c;
        minx = fminf(minx, x); maxx = fmaxf(maxx, x);
        miny = fminf(miny, y); maxy = fmaxf(maxy, y);
    }
    if (maxx < 0.f || maxy < 0.f || minx >= (float)w || miny >= (float)h) return 0;
    box[0] = minx < 0.f ? 0 : (int)floorf(minx);
    box[1] = miny < 0.f ? 0 : (int)floorf(miny);
    box[2] = maxx >= (float)w ? (int)w - 1 : (int)floorf(maxx);
    box[3] = maxy >= (float)h ? (int)h - 1 : (int)floorf(maxy);
    return 1;
}

/* Draw img over the pixels of box: alpha-blended into fb, or, with acc, added
 * as premultiplied (r, g, b, a) in 0..1 times gain to acc, a float buffer of
 * 4 per pixel whose top-left pixel is frame pixel (ax, ay), astride wide. */
static void blit_core(const rgba_image_t *img, float bx, float by, float dw, float dh,
                      float angle, const int box[4], uint32_t *fb, unsigned pitch,
                      float *acc, int ax, int ay, int astride, float gain, const float *cm)
{
    float s = sinf(angle), c = cosf(angle);
    /* image right = (c, s); image up = (s, -c) in frame coordinates */
    float hw = dw * 0.5f;
    const float m = 0.5f;             /* edge fade: 1 px, centred on the rect edge */
    int iw = (int)img->w, ih = (int)img->h;
    float ku = (float)iw / dw, kv = (float)ih / dh;
    for (int y = box[1]; y <= box[3]; y++) {
        for (int x = box[0]; x <= box[2]; x++) {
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
            if (cm) {                      /* recolour, staying a valid premultiplied colour */
                float top = a * 255.f;
                float nr = cm[0] * r + cm[1] * g + cm[2] * b;
                float ng = cm[3] * r + cm[4] * g + cm[5] * b;
                float nb = cm[6] * r + cm[7] * g + cm[8] * b;
                r = nr < 0.f ? 0.f : nr > top ? top : nr;
                g = ng < 0.f ? 0.f : ng > top ? top : ng;
                b = nb < 0.f ? 0.f : nb > top ? top : nb;
            }
            float inv = 1.f / 255.f;       /* premultiplied colour in 0..255 */
            if (acc) {
                float *q = &acc[((size_t)(y - ay) * astride + (x - ax)) * 4];
                float k = gain * inv * inv;
                q[0] += r * k; q[1] += g * k; q[2] += b * k; q[3] += a * gain * inv;
                continue;
            }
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

void draw_blit_rotated_cm(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                          const rgba_image_t *img, float bx, float by, float dw, float dh,
                          float angle, const float *cm)
{
    int box[4];
    if (fb && blit_box(w, h, img, bx, by, dw, dh, angle, box))
        blit_core(img, bx, by, dw, dh, angle, box, fb, pitch, NULL, 0, 0, 0, 0, cm);
}

void draw_blit_rotated(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                       const rgba_image_t *img, float bx, float by, float dw, float dh, float angle)
{
    draw_blit_rotated_cm(fb, w, h, pitch, img, bx, by, dw, dh, angle, NULL);
}

void draw_hue_matrix(float turns, float m[9])
{
    /* Rotation about the grey axis keeping luminance (Rec. 709 weights). */
    float a = turns * 6.28318530717958647692f, c = cosf(a), s = sinf(a);
    const float lr = 0.213f, lg = 0.715f, lb = 0.072f;
    m[0] = lr + c * (1 - lr) - s * lr;      m[1] = lg - c * lg - s * lg;        m[2] = lb - c * lb + s * (1 - lb);
    m[3] = lr - c * lr + s * 0.143f;        m[4] = lg + c * (1 - lg) + s * 0.140f; m[5] = lb - c * lb - s * 0.283f;
    m[6] = lr - c * lr - s * (1 - lr);      m[7] = lg - c * lg + s * lg;        m[8] = lb + c * (1 - lb) + s * lb;
}

int draw_blit_blur(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                   const rgba_image_t *const *imgs, const blit_pose_t *poses, int n,
                   const float *cm)
{
    if (!fb || !imgs || !poses || n < 1) return 0;
    int u[4] = { INT_MAX, INT_MAX, INT_MIN, INT_MIN }, any = 0;
    for (int i = 0; i < n; i++) {
        int b[4];
        const blit_pose_t *p = &poses[i];
        if (!blit_box(w, h, imgs[i], p->bx, p->by, p->dw, p->dh, p->angle, b)) continue;
        any = 1;
        if (b[0] < u[0]) u[0] = b[0];
        if (b[1] < u[1]) u[1] = b[1];
        if (b[2] > u[2]) u[2] = b[2];
        if (b[3] > u[3]) u[3] = b[3];
    }
    if (!any) return 0;
    int aw = u[2] - u[0] + 1, ah = u[3] - u[1] + 1;
    float *acc = calloc((size_t)aw * ah * 4, sizeof(float));
    if (!acc) return -1;
    for (int i = 0; i < n; i++) {
        int b[4];
        const blit_pose_t *p = &poses[i];
        if (blit_box(w, h, imgs[i], p->bx, p->by, p->dw, p->dh, p->angle, b))
            blit_core(imgs[i], p->bx, p->by, p->dw, p->dh, p->angle, b, NULL, 0,
                      acc, u[0], u[1], aw, 1.f / (float)n, cm);
    }
    for (int y = 0; y < ah; y++)
        for (int x = 0; x < aw; x++) {
            const float *q = &acc[((size_t)y * aw + x) * 4];
            if (q[3] <= 0.f) continue;
            uint32_t *d = &fb[(size_t)(y + u[1]) * pitch + (x + u[0])];
            uint32_t o = *d;
            float ia = 1.f - q[3];
            float c3[3] = { q[0] * 255.f + (float)((o >> 16) & 0xff) * ia,
                            q[1] * 255.f + (float)((o >> 8) & 0xff) * ia,
                            q[2] * 255.f + (float)(o & 0xff) * ia };
            unsigned v[3];
            for (int k = 0; k < 3; k++) {
                float f = c3[k] + 0.5f;
                v[k] = f <= 0.f ? 0 : f >= 255.f ? 255 : (unsigned)f;
            }
            *d = (v[0] << 16) | (v[1] << 8) | v[2];
        }
    free(acc);
    return 0;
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
