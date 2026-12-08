/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "../src/dance.h"

#define PI 3.14159265358979323846
#define DEG (PI / 180.0)
#define DT (1.0 / 240.0)
#define MAX_STEP (15.0 * BC_FRAME_H / 480) /* largest allowed jump between 240 Hz samples, px (15 px at 480) */
static int failures;
#define CHECK(c) do { if (!(c)) { printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

/* Measured numbers, printed at the end for the report. */
static double worst_margin = 1e9, max_jump, min_squash = 1e9, max_squash;

/* Regular beats k*0.5 for k = 0..n-1. */
static void beats_regular(dance_t *d, int n)
{
    for (int k = 0; k < n; k++)
        dance_beat(d, k * 0.5, 0.5);
}

/* Drive beats (times bt[], periods bp[]) and sample poses every DT from 0 to t_end,
 * delivering each beat before the first sample at or after its time. */
typedef void (*sample_fn)(double t, dance_pose_t p, void *ctx);
static void drive(dance_t *d, const double *bt, const double *bp, int n, double t_end,
                  sample_fn fn, void *ctx)
{
    int next = 0;
    long steps = (long)(t_end / DT + 0.5);
    for (long i = 0; i <= steps; i++) {
        double t = i * DT;
        while (next < n && bt[next] <= t + 1e-9) {
            dance_beat(d, bt[next], bp[next]);
            next++;
        }
        fn(t, dance_pose(d, t), ctx);
    }
}

static double margin_of(dance_pose_t p)
{
    double c = cos(p.angle), s = sin(p.angle);
    double rx = c, ry = s;           /* right */
    double ux = s, uy = -c;          /* up: angle < 0 leans left */
    double m = 1e9;
    for (int side = -1; side <= 1; side += 2)
        for (int top = 0; top <= 1; top++) {
            double x = p.x + side * p.w / 2 * rx + top * p.h * ux;
            double y = p.y + side * p.w / 2 * ry + top * p.h * uy;
            double e = fmin(fmin(x - BC_MARGIN, (BC_FRAME_W - BC_MARGIN) - x),
                            fmin(y - BC_MARGIN, (BC_FRAME_H - BC_MARGIN) - y));
            if (e < m) m = e;
        }
    return m;
}

static void test_layout_default(void)
{
    dance_layout_t l = dance_layout(0.85f, 100, 1.f, 1, 1.f);
    CHECK(fabsf(l.cone_h - 0.13f * BC_FRAME_H) <= 0.5f);
    CHECK(fabsf(l.cone_w - l.cone_h * 0.85f) < 1e-3f);
    CHECK(l.cx == BC_FRAME_W / 2.f);
    CHECK(fabsf(l.cy - (BC_FRAME_H / 2.f + l.cone_h / 2)) < 0.5f);
    CHECK(fabsf(l.spread - 2 * l.cone_w) < 1e-3f);
    CHECK(fabsf(l.rise - 0.5f * l.cone_h) < 1e-3f);
    CHECK(fabsf(l.apex - 0.8f * l.cone_h) < 1e-3f);
    CHECK(l.squash_max == 1.7f);
}

typedef struct { const dance_layout_t *l; double min_up_mid; int bad_angle; } plain_ctx;
static void plain_sample(double t, dance_pose_t p, void *v)
{
    plain_ctx *c = v;
    if (fabs(p.angle) >= 1e-3) c->bad_angle = 1;
    /* mid-flight of hop k: take-off 0.5k + 0.075, landing 0.5(k+1) */
    for (int k = 0; k <= 6; k++) {
        double mid = 0.5 * k + 0.075 + 0.2125;
        if (fabs(t - mid) < DT / 2) {
            double up = c->l->cy - p.y;
            if (up < c->min_up_mid) c->min_up_mid = up;
        }
    }
}

static void test_dance_off_in_place(void)
{
    dance_layout_t l = dance_layout(0.85f, 100, 1.f, 0, 1.f);
    CHECK(l.spread == 0.f);
    CHECK(l.rise == 0.f);
    dance_t *d = dance_new(&l);
    double bt[7], bp[7];
    for (int k = 0; k < 7; k++) { bt[k] = 0.5 * k; bp[k] = 0.5; }
    plain_ctx c = { &l, 1e9, 0 };
    drive(d, bt, bp, 7, 6.0, plain_sample, &c);
    CHECK(!c.bad_angle);
    CHECK(c.min_up_mid > 0.5 * l.apex && c.min_up_mid < 1e9);   /* every mid-flight sample is higher than half the apex */
    dance_free(d);

    d = dance_new(&l);
    beats_regular(d, 7);
    for (int k = 0; k <= 6; k++) {
        dance_pose_t p = dance_pose(d, 0.5 * (k + 1));
        CHECK(fabsf(p.x - l.cx) <= 0.5f && fabsf(p.y - l.cy) <= 0.5f);
        CHECK(fabsf(p.angle) < 1e-3f);
    }
    dance_free(d);
}

typedef struct { double worst; double cone_h; } fit_ctx;
static void fit_sample(double t, dance_pose_t p, void *v)
{
    (void)t;
    fit_ctx *c = v;
    double m = margin_of(p);
    if (m < c->worst) c->worst = m;
    if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.w) || !isfinite(p.h) || !isfinite(p.angle))
        c->worst = -1e9;
}

static void test_layout_fit_extremes(void)
{
    const float aspects[] = { 0.8f, 1.0f };
    const int sizes[] = { 50, 100, 200 };
    const float intens[] = { 0.25f, 1.f, 2.f, 5.f, 10.f };
    double bt[14], bp[14];
    for (int k = 0; k < 14; k++) { bt[k] = 0.5 * k; bp[k] = 0.5; }
    const float jellies[] = { 0.f, 1.f, 2.5f, 4.f };
    for (int j = 0; j < 4; j++)
    for (int dn = 0; dn <= 1; dn++)
        for (int a = 0; a < 2; a++)
            for (int s = 0; s < 3; s++)
                for (int i = 0; i < 5; i++) {
                    dance_layout_t l = dance_layout(aspects[a], sizes[s], intens[i], dn, jellies[j]);
                    float h = 0.13f * BC_FRAME_H * sizes[s] / 100.f;
                    CHECK(fabsf(l.cone_h - h) < 1e-3f);
                    CHECK(fabsf(l.cone_w - h * aspects[a]) < 1e-3f);
                    CHECK(l.squash_max >= 1.f && l.squash_max <= (jellies[j] > 1.f ? 2.5f : 1.7f));
                    CHECK(l.spread >= 0.f && l.apex >= 0.f);
                    dance_t *d = dance_new(&l);
                    fit_ctx c = { 1e9, l.cone_h };
                    drive(d, bt, bp, 14, 9.0, fit_sample, &c);
                    if (c.worst < 0)
                        printf("  jelly %.1f dance %d aspect %.2f size %d intensity %.2f: margin %.2f\n",
                               jellies[j], dn, aspects[a], sizes[s], intens[i], c.worst);
                    CHECK(c.worst >= 0);
                    if (c.worst < worst_margin) worst_margin = c.worst;
                    dance_free(d);
                }
}

static void test_dance_v_sequence(void)
{
    dance_layout_t l = dance_layout(0.85f, 100, 1.f, 1, 1.f);
    dance_t *d = dance_new(&l);
    beats_regular(d, 7);
    const float ex[6] = { -1, 0, 1, 0, -1, 0 };
    const float ey[6] = { 1, 0, 1, 0, 1, 0 };
    for (int k = 0; k < 6; k++) {
        dance_pose_t p = dance_pose(d, 0.5 * (k + 1));
        CHECK(fabsf((p.x - l.cx) - ex[k] * l.spread) <= 0.5f);
        CHECK(fabsf((l.cy - p.y) - ey[k] * l.rise) <= 0.5f);
    }
    dance_free(d);
}

static void test_dance_lands_on_beat(void)
{
    dance_layout_t l = dance_layout(0.85f, 100, 1.f, 1, 1.f);
    dance_t *d = dance_new(&l);
    beats_regular(d, 7);
    const float ey[6] = { 1, 0, 1, 0, 1, 0 };
    for (int k = 0; k < 6; k++) {
        double t = 0.5 * (k + 1);
        float spot_y = l.cy - ey[k] * l.rise;
        dance_pose_t before = dance_pose(d, t - 0.1);
        dance_pose_t p = dance_pose(d, t);
        CHECK(fabsf(p.y - spot_y) <= 0.5f);
        CHECK(before.y < spot_y - 1.f);
    }
    dance_free(d);
}

static void test_dance_tilt(void)
{
    dance_layout_t l = dance_layout(0.85f, 100, 1.f, 1, 1.f);
    dance_t *d = dance_new(&l);
    beats_regular(d, 7);
    dance_pose_t p = dance_pose(d, 0.075 + 0.2125);
    CHECK(p.angle < -0.1f);
    CHECK(p.angle >= -15 * DEG - 1e-3);
    /* L -> C and C -> R lean right, R -> C leans left */
    p = dance_pose(d, 0.5 + 0.2875);
    CHECK(p.angle > 0.1f);
    p = dance_pose(d, 1.0 + 0.2875);
    CHECK(p.angle > 0.1f);
    p = dance_pose(d, 1.5 + 0.2875);
    CHECK(p.angle < -0.1f);
    CHECK(p.angle >= -15 * DEG - 1e-3);
    dance_free(d);
}

typedef struct { float cone_h; int land_ok[7], off_ok[7]; double rest_h; } squash_ctx;
static void squash_sample(double t, dance_pose_t p, void *v)
{
    squash_ctx *c = v;
    double s = p.h / c->cone_h;
    if (s < min_squash) min_squash = s;
    if (s > max_squash) max_squash = s;
    for (int k = 0; k < 7; k++) {
        double land = 0.5 * (k + 1), off = 0.5 * k + 0.075;
        if (t > land && t <= land + 0.05 + 1e-9 && p.h < 0.95f * c->cone_h) c->land_ok[k] = 1;
        if (t > off && t <= off + 0.15 && p.h > 1.1f * c->cone_h) c->off_ok[k] = 1;
    }
    if (fabs(t - 6.4) < DT / 2) c->rest_h = p.h;   /* 2 s after the rest hop lands at 4.4 */
}

static void test_dance_squash(void)
{
    dance_layout_t l = dance_layout(0.85f, 100, 1.f, 1, 1.f);
    dance_t *d = dance_new(&l);
    double bt[7], bp[7];
    for (int k = 0; k < 7; k++) { bt[k] = 0.5 * k; bp[k] = 0.5; }
    squash_ctx c = { l.cone_h, {0}, {0}, 0 };
    drive(d, bt, bp, 7, 6.4, squash_sample, &c);
    for (int k = 0; k < 7; k++) {
        CHECK(c.land_ok[k]);
        CHECK(c.off_ok[k]);
    }
    CHECK(fabs(c.rest_h - l.cone_h) < 0.02 * l.cone_h);
    dance_free(d);
}

static void test_dance_rest(void)
{
    dance_layout_t l = dance_layout(0.85f, 100, 1.f, 1, 1.f);
    dance_t *d = dance_new(&l);
    beats_regular(d, 1);                /* one hop to L, then rest: hop back to C */
    dance_pose_t p = {0};
    for (double t = 0; t <= 2.5 + 1e-9; t += DT)
        p = dance_pose(d, t);
    p = dance_pose(d, 2.5);
    CHECK(fabsf(p.x - l.cx) <= 0.5f && fabsf(p.y - l.cy) <= 0.5f);
    CHECK(fabsf(p.angle) < 1e-3f);
    dance_beat(d, 3.0, 0.5);
    p = dance_pose(d, 3.5);
    CHECK(fabsf(p.x - (l.cx - l.spread)) <= 0.5f);
    CHECK(fabsf(p.y - (l.cy - l.rise)) <= 0.5f);
    dance_free(d);
}

typedef struct { int have; dance_pose_t prev; double jump; int nan; } cont_ctx;
static void cont_sample(double t, dance_pose_t p, void *v)
{
    (void)t;
    cont_ctx *c = v;
    if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.w) || !isfinite(p.h) || !isfinite(p.angle))
        c->nan = 1;
    if (c->have) {
        double j = fmax(fabs(p.x - c->prev.x), fabs(p.y - c->prev.y));
        if (j > c->jump) c->jump = j;
    }
    c->prev = p;
    c->have = 1;
}

static void test_dance_continuous(void)
{
    const double bt[] = { 0, 0.31, 0.45, 0.9, 1.6, 1.75, 2.4 };
    double bp[7];
    bp[0] = 0.5;
    for (int k = 1; k < 7; k++) {
        double g = bt[k] - bt[k - 1];
        bp[k] = g < 0.25 ? 0.25 : g > 0.8 ? 0.8 : g;
    }
    for (int dn = 0; dn <= 1; dn++) {
        dance_layout_t l = dance_layout(0.85f, 100, 1.f, dn, 1.f);
        dance_t *d = dance_new(&l);
        cont_ctx c = {0};
        drive(d, bt, bp, 7, 5.0, cont_sample, &c);
        CHECK(!c.nan);
        CHECK(c.jump < MAX_STEP);
        if (c.jump > max_jump) max_jump = c.jump;
        dance_free(d);
    }
}

/* Sample poses every DT over [t0, t1], tracking the largest per-sample jump. */
static double sample_jump(dance_t *d, double t0, double t1, dance_pose_t *last)
{
    double jump = 0;
    dance_pose_t prev = dance_pose(d, t0);
    long n = (long)((t1 - t0) / DT + 0.5);
    for (long i = 1; i <= n; i++) {
        dance_pose_t p = dance_pose(d, t0 + i * DT);
        double j = fmax(fabs(p.x - prev.x), fabs(p.y - prev.y));
        if (!isfinite(j)) j = 1e9;
        if (j > jump) jump = j;
        prev = p;
    }
    if (last) *last = prev;
    return jump;
}

static void test_dance_late_beat(void)
{
    dance_layout_t l = dance_layout(0.85f, 100, 1.f, 1, 1.f);
    /* 80 ms late, period 0.25, on the R -> C move */
    dance_t *d = dance_new(&l);
    beats_regular(d, 3);
    double j = sample_jump(d, 0, 1.58, NULL);
    dance_beat(d, 1.5, 0.25);
    j = fmax(j, sample_jump(d, 1.58, 3.5, NULL));
    CHECK(j < MAX_STEP);
    if (j > max_jump) max_jump = j;
    dance_free(d);
    /* very stale: a beat dated 1 s in the past */
    d = dance_new(&l);
    beats_regular(d, 3);
    j = sample_jump(d, 0, 2.5, NULL);
    dance_beat(d, 1.5, 0.5);
    j = fmax(j, sample_jump(d, 2.5, 4.5, NULL));
    CHECK(j < MAX_STEP);
    if (j > max_jump) max_jump = j;
    dance_free(d);
}

static void test_dance_rest_before_pose(void)
{
    dance_layout_t l = dance_layout(0.85f, 100, 1.f, 1, 1.f);
    dance_t *d = dance_new(&l);
    beats_regular(d, 1);
    sample_jump(d, 0, 0.8, NULL);     /* cone at L, rest (1.0) not reached yet */
    dance_beat(d, 3.0, 0.5);
    dance_pose_t p = dance_pose(d, 3.0);
    CHECK(fabsf(p.x - l.cx) <= 0.5f && fabsf(p.y - l.cy) <= 0.5f);
    double j = sample_jump(d, 3.0, 3.5, &p);
    CHECK(j < MAX_STEP);
    CHECK(fabsf(p.x - (l.cx - l.spread)) <= 0.5f);
    CHECK(fabsf(p.y - (l.cy - l.rise)) <= 0.5f);
    dance_free(d);
}

/* Squash range and how long the wobble lasts after the last landing (|s-1| > 2 %). */
static void jelly_stats(float jelly, double *lo, double *hi, double *settle)
{
    dance_layout_t l = dance_layout(0.85f, 100, 1.f, 0, jelly);
    dance_t *d = dance_new(&l);
    beats_regular(d, 4);                  /* last landing at 2.0 s */
    *lo = 1e9; *hi = 0; *settle = 2.0;
    for (double t = 0; t <= 4.0; t += DT) {
        dance_pose_t p = dance_pose(d, t);
        double s = p.h / l.cone_h;
        if (s < *lo) *lo = s;
        if (s > *hi) *hi = s;
        if (t > 2.0 && fabs(s - 1) > 0.02) *settle = t;
    }
    dance_free(d);
}

static void test_dance_jelly(void)
{
    double lo0, hi0, st0, lo1, hi1, st1, lo3, hi3, st3;
    jelly_stats(0.f, &lo0, &hi0, &st0);
    jelly_stats(1.f, &lo1, &hi1, &st1);
    jelly_stats(3.f, &lo3, &hi3, &st3);
    printf("  jelly 0: squash %.2f..%.2f; 1: %.2f..%.2f, settles %.2f s; 3: %.2f..%.2f, settles %.2f s\n",
           lo0, hi0, lo1, hi1, st1, lo3, hi3, st3);
    CHECK(lo0 > 0.999 && hi0 < 1.001);              /* rigid */
    CHECK(lo3 < lo1 - 0.1 && hi3 > hi1 + 0.1);      /* squishier */
    CHECK(st3 > st1 + 0.3);                         /* wobbles longer */
}

/* Mix: every 4-beat loop is either the V (L, C, R, C) or four hops at C,
 * both kinds show up, and the sequence follows the seed. */
static void test_dance_mix(void)
{
    dance_layout_t l = dance_layout(0.85f, 100, 1.f, 1, 1.f);
    int kinds[2] = { 0, 0 }, bad = 0;
    char seq[2][11] = { "", "" };
    for (int run = 0; run < 2; run++) {
        dance_t *d = dance_new(&l);
        dance_set_mix(d, 1, 12345);
        beats_regular(d, 40);
        for (int loop = 0; loop < 10; loop++) {
            int v = 0, c = 0;
            for (int k = 0; k < 4; k++) {
                dance_pose_t p = dance_pose(d, 0.5 * (4 * loop + k + 1));
                float dx = p.x - l.cx;
                const float ex[4] = { -1, 0, 1, 0 };
                if (fabsf(dx - ex[k] * l.spread) <= 0.5f) v++;
                if (fabsf(dx) <= 0.5f && fabsf(p.y - l.cy) <= 0.5f) c++;
            }
            if (v == 4) { kinds[1]++; seq[run][loop] = 'V'; }
            else if (c == 4) { kinds[0]++; seq[run][loop] = '.'; }
            else bad++;
        }
        dance_free(d);
    }
    printf("  loops: %s and %s (V = V bounce, . = in place)\n", seq[0], seq[1]);
    CHECK(bad == 0);
    CHECK(kinds[0] > 0 && kinds[1] > 0);
    CHECK(strcmp(seq[0], seq[1]) == 0);
}

#define RUN(t) do { int before = failures; t(); printf("%s %s\n", failures == before ? "ok  " : "FAIL", #t); } while (0)

int main(void)
{
    RUN(test_layout_default);
    RUN(test_dance_off_in_place);
    RUN(test_layout_fit_extremes);
    RUN(test_dance_v_sequence);
    RUN(test_dance_jelly);
    RUN(test_dance_mix);
    RUN(test_dance_lands_on_beat);
    RUN(test_dance_tilt);
    RUN(test_dance_squash);
    RUN(test_dance_rest);
    RUN(test_dance_continuous);
    RUN(test_dance_late_beat);
    RUN(test_dance_rest_before_pose);
    printf("  worst fit margin %.2f px, max per-sample jump %.2f px, squash %.3f..%.3f\n",
           worst_margin, max_jump, min_squash, max_squash);
    return failures ? 1 : 0;
}
