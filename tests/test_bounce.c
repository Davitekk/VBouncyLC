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

static int count_beats(beat_detector_t *d, const float *buf, unsigned frames, unsigned ch)
{
    int beats = 0;
    for (unsigned off = 0; off < frames; off += 1024) {
        unsigned n = frames - off < 1024 ? frames - off : 1024;
        if (beat_feed(d, buf + (size_t)off * ch, n, ch) > 0) beats++;
    }
    return beats;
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
static void test_beat_over_drone(void) { CHECK(run(44100, 2, 4, s_drone_kick) >= 6); }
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
