/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/draw.h"

#define W 64
#define H 48
#define P 72
#define GUARD 0xDEADBEEFu
#define BG 0x101820u

static uint32_t fb[P * H];
static int fails;

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void reset(uint32_t bg)
{
    for (unsigned y = 0; y < H; y++)
        for (unsigned x = 0; x < P; x++)
            fb[y * P + x] = x < W ? bg : GUARD;
}
static int guards_ok(void)
{
    for (unsigned y = 0; y < H; y++)
        for (unsigned x = W; x < P; x++)
            if (fb[y * P + x] != GUARD) return 0;
    return 1;
}
static uint32_t px(int x, int y) { return fb[y * P + x]; }

static void test_clear(void)
{
    reset(0);
    draw_clear(fb, W, H, P, BG);
    int all = 1;
    for (unsigned y = 0; y < H; y++)
        for (unsigned x = 0; x < W; x++)
            if (px(x, y) != BG) all = 0;
    CHECK(all);
    CHECK(guards_ok());
    puts("ok test_clear");
}

static void test_fallback_cone(void)
{
    rgba_image_t img;
    CHECK(draw_fallback_cone(&img, 128) == 0);
    CHECK(img.w == 128 && img.h == 128);
    CHECK((img.px[0] >> 24) == 0);
    int orange = 0, white = 0;
    for (unsigned i = 0; i < img.w * img.h; i++) {
        uint32_t p = img.px[i];
        unsigned r = (p >> 16) & 0xff, g = (p >> 8) & 0xff, b = p & 0xff;
        if (r > 200 && g >= 80 && g <= 180 && b < 80) orange = 1;
        if (r > 220 && g > 220 && b > 220) white = 1;
    }
    CHECK(orange);
    CHECK(white);
    free(img.px);
    puts("ok test_fallback_cone");
}

static void test_rot_upright(void)
{
    uint32_t src[4] = { 0xFF00FF00, 0xFF00FF00, 0xFF00FF00, 0xFF00FF00 };
    rgba_image_t img = { 2, 2, src };
    reset(BG);
    draw_blit_rotated(fb, W, H, P, &img, 32, 40, 10, 20, 0.0f);
    CHECK(px(32, 30) == 0x00FF00);
    CHECK(px(32, 42) == BG);
    CHECK(px(20, 30) == BG);
    CHECK(guards_ok());
    puts("ok test_rot_upright");
}

static void test_rot_right_90(void)
{
    uint32_t src[4] = { 0xFF00FF00, 0xFF00FF00, 0xFF00FF00, 0xFF00FF00 };
    rgba_image_t img = { 2, 2, src };
    reset(BG);
    draw_blit_rotated(fb, W, H, P, &img, 32, 40, 10, 20, 1.5707963f);
    CHECK(px(45, 40) == 0x00FF00);
    CHECK(px(32, 25) == BG);
    CHECK(guards_ok());
    puts("ok test_rot_right_90");
}

static void test_rot_half_alpha(void)
{
    uint32_t src[4] = { 0x80FFFFFF, 0x80FFFFFF, 0x80FFFFFF, 0x80FFFFFF };
    rgba_image_t img = { 2, 2, src };
    reset(0);
    draw_blit_rotated(fb, W, H, P, &img, 32, 40, 10, 20, 0.0f);
    uint32_t p = px(32, 30);
    for (int s = 0; s < 24; s += 8) {
        unsigned c = (p >> s) & 0xff;
        CHECK(c >= 0x7C && c <= 0x84);
    }
    puts("ok test_rot_half_alpha");
}

static void test_rot_clipped(void)
{
    uint32_t src[4] = { 0xFF00FF00, 0xFF00FF00, 0xFF00FF00, 0xFF00FF00 };
    rgba_image_t img = { 2, 2, src };
    reset(BG);
    draw_blit_rotated(fb, W, H, P, &img, -50, 500, 400, 400, 0.7f);
    draw_blit_rotated(fb, W, H, P, &img, 32, 24, 1e30f, 1e30f, 0.3f);
    draw_blit_rotated(fb, W, H, P, &img, 32, 24, 0, 10, 0.3f);
    draw_blit_rotated(fb, W, H, P, &img, 32, 24, 10, 10, __builtin_nanf(""));
    draw_blit_rotated(fb, W, H, P, &img, 1e30f, -1e30f, 10, 10, 0.3f);
    CHECK(guards_ok());
    puts("ok test_rot_clipped");
}

static void test_crop_alpha(void)
{
    uint32_t *src = calloc(100, 4);
    for (int y = 2; y <= 8; y++)
        for (int x = 3; x <= 6; x++) src[y * 10 + x] = 0xFF123456;
    rgba_image_t img = { 10, 10, src };
    CHECK(image_crop_alpha(&img) == 0);
    CHECK(img.w == 4 && img.h == 7);
    int all = 1;
    for (unsigned i = 0; i < img.w * img.h; i++) if (img.px[i] != 0xFF123456) all = 0;
    CHECK(all);
    free(img.px);
    puts("ok test_crop_alpha");
}

static void test_downscale_box(void)
{
    rgba_image_t img = { 256, 256, malloc(256 * 256 * 4) };
    for (unsigned y = 0; y < 256; y++)
        for (unsigned x = 0; x < 256; x++)
            img.px[y * 256 + x] = x < 128 ? 0xFFFF0000u : 0u;
    CHECK(image_downscale_box(&img, 64) == 0);
    CHECK(img.w == 64 && img.h == 64);
    CHECK(img.px[32 * 64 + 10] == 0xFFFF0000u);
    CHECK(img.px[32 * 64 + 50] == 0u);
    int fringe = 0;
    for (unsigned i = 0; i < img.w * img.h; i++)
        if ((img.px[i] >> 24) && ((img.px[i] >> 16) & 0xff) < 0xF0) fringe = 1;
    CHECK(!fringe);
    free(img.px);
    puts("ok test_downscale_box");
}

static void test_rot_edge_fade(void)
{
    uint32_t src[64];
    for (int i = 0; i < 64; i++) src[i] = 0xFF00FF00;
    rgba_image_t img = { 8, 8, src };
    reset(0);
    draw_blit_rotated(fb, W, H, P, &img, 32, 40, 20, 20, 0.2618f);
    int mid = 0;
    for (unsigned y = 0; y < H; y++)
        for (unsigned x = 0; x < W; x++) {
            unsigned g = (px(x, y) >> 8) & 0xff;
            if (g > 0 && g < 0xFF) mid++;
        }
    CHECK(mid >= 8);
    CHECK(guards_ok());
    puts("ok test_rot_edge_fade");
}

static void test_downscale_unaligned(void)
{
    rgba_image_t img = { 256, 256, malloc(256 * 256 * 4) };
    for (unsigned y = 0; y < 256; y++)
        for (unsigned x = 0; x < 256; x++)
            img.px[y * 256 + x] = x < 129 ? 0xFFFF0000u : 0u;
    CHECK(image_downscale_box(&img, 124) == 0);
    CHECK(img.h == 124);
    int fringe = 0, partial = 0;
    for (unsigned i = 0; i < img.w * img.h; i++) {
        uint32_t p = img.px[i];
        if ((p >> 24) && ((p >> 16) & 0xff) < 0xF0) fringe = 1;
        if ((p >> 24) && (p >> 24) < 0xFF) partial = 1;
    }
    CHECK(!fringe);
    CHECK(partial);
    free(img.px);
    puts("ok test_downscale_unaligned");
}

static void test_downscale_noop(void)
{
    uint32_t src[16];
    for (int i = 0; i < 16; i++) src[i] = 0xFF000000u | (uint32_t)i;
    rgba_image_t img = { 4, 4, src };
    CHECK(image_downscale_box(&img, 4) == 0);
    CHECK(image_downscale_box(&img, 9) == 0);
    CHECK(img.w == 4 && img.h == 4 && img.px == src && src[5] == 0xFF000005u);
    puts("ok test_downscale_noop");
}

/* RMS error (green, interior rows) of an upright blit of 96-row stripes,
 * 10 rows per period, squashed to dh, against the exact box average of the
 * source rows each frame pixel covers; from_half draws from a half-height
 * box-downscaled copy, as the glue does for strong squash. */
static double squash_rms(int from_half, float dh, float by)
{
    const unsigned iw = 16, ih = 96;
    rgba_image_t img = { iw, ih, malloc(iw * ih * 4) };
    for (unsigned y = 0; y < ih; y++)
        for (unsigned x = 0; x < iw; x++)
            img.px[y * iw + x] = (y / 5) % 2 ? 0xFF000000u : 0xFFFFFFFFu;
    if (from_half) CHECK(image_downscale_box(&img, ih / 2) == 0);
    reset(0);
    draw_blit_rotated(fb, W, H, P, &img, 32, by, 16, dh, 0);
    double se = 0;
    int n = 0;
    for (int y = (int)ceilf(by - dh) + 1; y < (int)by - 1; y++) {
        double v0 = (y - (by - dh)) * ih / dh, v1 = (y + 1 - (by - dh)) * ih / dh, s = 0;
        for (int r = (int)v0; r <= (int)v1 && r < (int)ih; r++) {
            double lo = r > v0 ? r : v0, hi = r + 1 < v1 ? r + 1 : v1;
            if (hi > lo && (r / 5) % 2 == 0) s += 255 * (hi - lo);
        }
        double e = (double)((px(32, y) >> 8) & 0xff) - s / (v1 - v0);
        se += e * e;
        n++;
    }
    free(img.px);
    return sqrt(se / n);
}

static void test_squash_half_copy(void)
{
    double full = 0, half = 0;
    for (int k = 0; k < 10; k++) {   /* sub-pixel positions, as during a hop */
        full += squash_rms(0, 0.45f * 48, 40 + 0.1f * (float)k) / 10;
        half += squash_rms(1, 0.45f * 48, 40 + 0.1f * (float)k) / 10;
    }
    printf("  squash 0.45 of a 2H image: rms error %.1f from it, %.1f from the half copy\n", full, half);
    CHECK(half < 0.7 * full);
    CHECK(guards_ok());
    puts("ok test_squash_half_copy");
}

/* Blur of identical poses = one plain blit; of two far-apart poses = each at
 * half strength; clipped and empty input leave the frame alone. */
static void test_blur(void)
{
    static uint32_t ref[P * H];
    uint32_t src[4] = { 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF };
    rgba_image_t img = { 2, 2, src };
    const rgba_image_t *imgs[3] = { &img, &img, &img };
    blit_pose_t same[3] = { { 32, 40, 10, 20, 0.3f }, { 32, 40, 10, 20, 0.3f }, { 32, 40, 10, 20, 0.3f } };

    reset(BG);
    draw_blit_rotated(fb, W, H, P, &img, 32, 40, 10, 20, 0.3f);
    memcpy(ref, fb, sizeof fb);
    reset(BG);
    CHECK(draw_blit_blur(fb, W, H, P, imgs, same, 3, NULL) == 0);
    int worst = 0;
    for (int i = 0; i < P * H; i++)
        for (int sh = 0; sh < 24; sh += 8) {
            int d = abs((int)((fb[i] >> sh) & 0xff) - (int)((ref[i] >> sh) & 0xff));
            if (d > worst) worst = d;
        }
    CHECK(worst <= 1);
    CHECK(guards_ok());

    blit_pose_t apart[2] = { { 16, 40, 10, 20, 0 }, { 48, 40, 10, 20, 0 } };
    reset(0);
    CHECK(draw_blit_blur(fb, W, H, P, imgs, apart, 2, NULL) == 0);
    for (int sh = 0; sh < 24; sh += 8) {
        unsigned a = (px(16, 30) >> sh) & 0xff, b = (px(48, 30) >> sh) & 0xff;
        CHECK(a >= 126 && a <= 129 && b >= 126 && b <= 129);
    }
    CHECK(px(32, 30) == 0);

    blit_pose_t off[1] = { { -500, -500, 10, 20, 0 } };
    reset(BG);
    CHECK(draw_blit_blur(fb, W, H, P, imgs, off, 1, NULL) == 0);
    CHECK(draw_blit_blur(fb, W, H, P, imgs, off, 0, NULL) == 0);
    CHECK(px(32, 30) == BG && guards_ok());
    puts("ok test_blur");
}

static void test_hue(void)
{
    float m[9];
    draw_hue_matrix(0.f, m);
    for (int i = 0; i < 9; i++) CHECK(fabsf(m[i] - (i % 4 == 0 ? 1.f : 0.f)) < 1e-5f);

    uint32_t white[4] = { 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF };
    uint32_t orange[4] = { 0xFFFF8000, 0xFFFF8000, 0xFFFF8000, 0xFFFF8000 };
    rgba_image_t wi = { 2, 2, white }, oi = { 2, 2, orange };
    for (int k = 0; k < 8; k++) {
        draw_hue_matrix(k / 8.f, m);
        reset(0);
        draw_blit_rotated_cm(fb, W, H, P, &wi, 32, 40, 10, 20, 0, m);
        uint32_t p = px(32, 30);
        for (int sh = 0; sh < 24; sh += 8) CHECK(((p >> sh) & 0xff) >= 0xFB); /* white stays white */
    }
    draw_hue_matrix(0.5f, m);
    reset(0);
    draw_blit_rotated_cm(fb, W, H, P, &oi, 32, 40, 10, 20, 0, m);
    uint32_t p = px(32, 30);
    unsigned r = (p >> 16) & 0xff, b = p & 0xff;
    printf("  orange at half a turn: %06X\n", p);
    CHECK(b > r + 60);                                                       /* now blue */
    CHECK(guards_ok());
    puts("ok test_hue");
}

int main(void)
{
    test_clear();
    test_fallback_cone();
    test_rot_upright();
    test_rot_right_90();
    test_rot_half_alpha();
    test_rot_clipped();
    test_crop_alpha();
    test_downscale_box();
    test_rot_edge_fade();
    test_downscale_unaligned();
    test_downscale_noop();
    test_squash_half_copy();
    test_blur();
    test_hue();
    return fails ? 1 : 0;
}
