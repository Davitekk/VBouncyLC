/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../src/bounce.h"

#define TAU 6.28318530717958647692
static int failures;
#define CHECK(c) do { if (!(c)) { printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

typedef float (*sig_fn)(double t);

static float *gen(unsigned rate, unsigned ch, double secs, sig_fn fn, unsigned *frames)
{
    unsigned n = (unsigned)(rate * secs);
    float *buf = malloc(sizeof(float) * n * ch);
    for (unsigned i = 0; i < n; i++) {
        float v = fn((double)i / rate);
        for (unsigned c = 0; c < ch; c++) buf[i * ch + c] = v;
    }
    *frames = n;
    return buf;
}

/* Deterministic RNG for random block sizes. */
static unsigned rng_state;
static unsigned rng(void) { rng_state = rng_state * 1103515245u + 12345u; return rng_state >> 8; }

/* Feed blocks of blk frames (0: random 64..4096) starting at frame `from`;
 * count beats at or after frame `count_from`. */
static int count_beats_blk(beat_detector_t *d, const float *buf, unsigned frames,
                           unsigned ch, unsigned blk, unsigned count_from)
{
    int beats = 0;
    rng_state = 12345;
    for (unsigned off = 0; off < frames; ) {
        unsigned want = blk ? blk : 64 + rng() % 4033;
        unsigned n = frames - off < want ? frames - off : want;
        if (beat_feed(d, buf + (size_t)off * ch, n, ch) > 0 && off + n > count_from)
            beats++;
        off += n;
    }
    return beats;
}

static int count_beats(beat_detector_t *d, const float *buf, unsigned frames, unsigned ch)
{
    return count_beats_blk(d, buf, frames, ch, 1024, 0);
}

static float s_zero(double t) { (void)t; return 0; }
static float s_kick(double t)
{
    double tau = fmod(t, 0.5);
    return tau < 0.08 ? 0.8 * sin(TAU * 60 * tau) * exp(-30 * tau) : 0;
}
static float s_hihat(double t)
{
    double tau = fmod(t, 0.5);
    return tau < 0.08 ? 0.8 * sin(TAU * 5000 * tau) * exp(-30 * tau) : 0;
}
static float s_drone_kick(double t) { return s_kick(t) + 0.3 * sin(TAU * 100 * t); }
static float s_silence_then_kick(double t) { return t < 2.0 ? 0 : s_kick(t - 2.0); }
static float s_drone(double t) { return 0.3 * sin(TAU * 100 * t); }
static float s_silence_then_tone(double t) { return t < 2.0 ? 0 : 0.3 * sin(TAU * 100 * t); }
/* Kicks every 0.5 s over a bass line that changes note every 0.25 s. */
static float s_kick_bassline(double t)
{
    static const double notes[] = { 41.2, 55, 49, 61.7, 73.4, 65.4, 55, 46.2 };
    double ph = fmod(t, 0.25);
    double env = ph < 0.01 ? ph / 0.01 : 1.0;
    return s_kick(t) + 0.25 * env * sin(TAU * notes[(int)(t / 0.25) % 8] * t);
}

static int run(unsigned rate, unsigned ch, double secs, sig_fn fn)
{
    unsigned frames;
    float *buf = gen(rate, ch, secs, fn, &frames);
    beat_detector_t d;
    beat_init(&d, rate);
    int n = count_beats(&d, buf, frames, ch);
    free(buf);
    return n;
}

static void test_beat_silence(void) { CHECK(run(44100, 2, 4, s_zero) == 0); }
static void test_beat_kicks(void) { int n = run(44100, 2, 4, s_kick); CHECK(n >= 7 && n <= 9); }
static void test_beat_hihat_ignored(void) { CHECK(run(44100, 2, 4, s_hihat) == 0); }
static void test_beat_rates_and_channels(void)
{
    int n;
    n = run(48000, 1, 4, s_kick); CHECK(n >= 7 && n <= 9);
    n = run(96000, 2, 4, s_kick); CHECK(n >= 7 && n <= 9);
    n = run(44100, 6, 4, s_kick); CHECK(n >= 7 && n <= 9);
}
static void test_beat_over_drone(void) { int n = run(44100, 2, 4, s_drone_kick); CHECK(n >= 7 && n <= 9); }

/* Detection must not depend on how the decoder slices the audio
 * (MP3 gives 1152-frame blocks, Vorbis varies). */
static const unsigned block_sizes[] = { 1024, 1152, 576, 4096, 0 /* random 64..4096 */ };
#define N_BLOCK_SIZES (sizeof block_sizes / sizeof *block_sizes)

static int run_blk(double secs, sig_fn fn, unsigned blk, double count_from_s)
{
    unsigned frames;
    float *buf = gen(44100, 2, secs, fn, &frames);
    beat_detector_t d;
    beat_init(&d, 44100);
    int n = count_beats_blk(&d, buf, frames, 2, blk, (unsigned)(count_from_s * 44100));
    free(buf);
    return n;
}

static void test_beat_drone_any_block_size(void)
{
    for (unsigned i = 0; i < N_BLOCK_SIZES; i++) {
        int n = run_blk(8, s_drone, block_sizes[i], 0.5);
        if (n != 0) printf("  block %u: %d beats on a steady drone\n", block_sizes[i], n);
        CHECK(n == 0);
    }
}

static void test_beat_bassline_any_block_size(void)
{
    for (unsigned i = 0; i < N_BLOCK_SIZES; i++) {
        int n = run_blk(4, s_kick_bassline, block_sizes[i], 0);
        if (n < 7 || n > 9) printf("  block %u: %d beats, want 7..9\n", block_sizes[i], n);
        CHECK(n >= 7 && n <= 9);
    }
}

/* Sound starting after silence gives at most one hop, not a burst. */
static void test_beat_tone_after_silence(void)
{
    for (unsigned i = 0; i < N_BLOCK_SIZES; i++) {
        int n = run_blk(6, s_silence_then_tone, block_sizes[i], 0);
        if (n > 1) printf("  block %u: %d beats on a beatless tone\n", block_sizes[i], n);
        CHECK(n <= 1);
    }
}
static void test_beat_after_silence(void)
{
    unsigned frames;
    float *buf = gen(44100, 2, 6, s_silence_then_kick, &frames);
    beat_detector_t d;
    beat_init(&d, 44100);
    int n = count_beats(&d, buf, frames, 2);
    free(buf);
    CHECK(n >= 7 && n <= 9);
    CHECK(isfinite(d.avg) && isfinite(d.lp));
}
static void test_beat_zero_frames(void)
{
    beat_detector_t d;
    beat_init(&d, 44100);
    CHECK(beat_feed(&d, NULL, 0, 2) == 0);
}

static void test_beat_nan_recovers(void)
{
    unsigned frames;
    float *buf = gen(44100, 2, 4, s_kick, &frames);
    beat_detector_t d;
    beat_init(&d, 44100);
    float bad[2048];
    for (int i = 0; i < 2048; i++) bad[i] = i == 100 ? NAN : 0.f;
    CHECK(beat_feed(&d, bad, 1024, 2) == 0);
    CHECK(isfinite(d.avg) && isfinite(d.lp));
    int n = count_beats(&d, buf, frames, 2);
    free(buf);
    CHECK(n >= 7 && n <= 9);
}

static void test_phys_rest(void)
{
    cone_phys_t p; phys_init(&p);
    for (int i = 0; i < 200; i++) phys_step(&p, 1.0f / 60);
    CHECK(p.y == 0);
    CHECK(fabsf(p.squash - 1) < 0.02f);
}
static void test_phys_jump_and_land(void)
{
    cone_phys_t p; phys_init(&p);
    phys_kick(&p, 1);
    float max = 0;
    int ok = 1;
    for (int i = 0; i < 120; i++) {
        phys_step(&p, 1.0f / 60);
        if (p.y > max) max = p.y;
        if (p.y < 0) ok = 0;
    }
    CHECK(max > 50);
    CHECK(ok);
    CHECK(p.y == 0);
    CHECK(fabsf(p.squash - 1) < 0.02f);
}
static float peak(float strength)
{
    cone_phys_t p; phys_init(&p);
    phys_kick(&p, strength);
    float max = 0;
    for (int i = 0; i < 120; i++) { phys_step(&p, 1.0f / 60); if (p.y > max) max = p.y; }
    return max;
}
static void test_phys_stronger_higher(void) { CHECK(peak(2) > peak(0.3f)); }
static void test_phys_huge_dt(void)
{
    cone_phys_t p; phys_init(&p);
    phys_kick(&p, 2);
    phys_step(&p, 5.0f);
    CHECK(isfinite(p.y) && p.y >= 0 && p.y <= 1000);
    CHECK(isfinite(p.squash));
}

/* Whole cone stays on screen for any tempo/strength, in 1024-frame steps. */
static void test_phys_cone_stays_on_screen(void)
{
    const float strengths[] = { 0.2f, 0.4f, 1.f, 2.f };
    const float dt = 1024.f / 44100.f;
    float worst = 1e9f;
    for (unsigned si = 0; si < sizeof strengths / sizeof *strengths; si++)
        for (int period = 7; period <= 40; period++) { /* 0.16 .. 0.93 s */
            cone_phys_t p; phys_init(&p);
            for (int i = 0; i < 2000; i++) {
                if (i % period == 0) phys_kick(&p, strengths[si]);
                phys_step(&p, dt);
                float top = BC_FLOOR_Y - p.y - BC_CONE_H * p.squash;
                if (top < worst) worst = top;
                CHECK(p.y >= 0);
            }
        }
    CHECK(worst >= BC_TOP_MARGIN - 0.01f);
}

#define RUN(t) do { int before = failures; t(); printf("%s %s\n", failures == before ? "ok  " : "FAIL", #t); } while (0)

int main(void)
{
    RUN(test_beat_silence);
    RUN(test_beat_kicks);
    RUN(test_beat_hihat_ignored);
    RUN(test_beat_rates_and_channels);
    RUN(test_beat_over_drone);
    RUN(test_beat_drone_any_block_size);
    RUN(test_beat_bassline_any_block_size);
    RUN(test_beat_tone_after_silence);
    RUN(test_beat_after_silence);
    RUN(test_beat_zero_frames);
    RUN(test_beat_nan_recovers);
    RUN(test_phys_rest);
    RUN(test_phys_jump_and_land);
    RUN(test_phys_stronger_higher);
    RUN(test_phys_huge_dt);
    RUN(test_phys_cone_stays_on_screen);
    return failures ? 1 : 0;
}
