/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../src/bounce.h"
#include "../src/tempo.h"

#define TAU 6.28318530717958647692
static int failures;
#define CHECK(c) do { if (!(c)) { printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

typedef float (*sig_fn)(double t);

/* Deterministic RNG for random block sizes. */
static unsigned rng_state;
static unsigned rng(void) { rng_state = rng_state * 1103515245u + 12345u; return rng_state >> 8; }

/* ---- signals ---------------------------------------------------------- */

static double g_bpm = 120;   /* tempo of the s_kicks family */

static double kick_wave(double tau)
{
    return tau >= 0 && tau < 0.08 ? 0.8 * sin(TAU * 60 * tau) * exp(-30 * tau) : 0;
}
static double hat_wave(double tau)
{
    return tau >= 0 && tau < 0.08 ? 0.8 * sin(TAU * 5000 * tau) * exp(-30 * tau) : 0;
}

static float s_kicks(double t) { return kick_wave(fmod(t, 60 / g_bpm)); }

/* 4-beat bar: kicks at beats 0, 2, 2.5, a bass pluck every beat,
 * hi-hats every half beat. */
static float s_syncopated(double t)
{
    double p = 60 / g_bpm;
    double bar = fmod(t, 4 * p), beat = fmod(t, p), half = fmod(t, p / 2);
    double v = kick_wave(bar) + kick_wave(bar - 2 * p) + kick_wave(bar - 2.5 * p);
    v += 0.3 * sin(TAU * 80 * beat) * exp(-12 * beat);
    v += hat_wave(half);
    return v;
}

/* 120 BPM for 20 s, then 140 BPM. */
static float s_change(double t)
{
    return t < 20 ? kick_wave(fmod(t, 0.5)) : kick_wave(fmod(t - 20, 60.0 / 140));
}

/* Kicks 0-10 s, silence 10-13 s, kicks again from 13 s. */
static float s_gap(double t)
{
    if (t < 10) return kick_wave(fmod(t, 0.5));
    if (t < 13) return 0;
    return kick_wave(fmod(t - 13, 0.5));
}

static float s_hats(double t) { return hat_wave(fmod(t, 0.5)); }

/* House/disco: 120 BPM kicks plus an 80 Hz bass hit on every offbeat. */
static float s_offbeat_bass(double t)
{
    double beat = fmod(t, 0.5), off = beat - 0.25;
    double v = kick_wave(beat);
    if (off >= 0 && off < 0.08) v += 0.6 * sin(TAU * 80 * off) * exp(-30 * off);
    return v;
}

/* 6 s of hi-hats only, then 120 BPM kicks. */
static float s_late_bass(double t)
{
    return t < 6 ? hat_wave(fmod(t, 0.5)) : kick_wave(fmod(t - 6, 0.5));
}

/* 120 BPM; every onset from 15 s on comes 0.2 s late. */
static float s_shifted(double t)
{
    if (t < 15) return kick_wave(fmod(t, 0.5));
    return kick_wave(fmod(t - 15.2, 0.5)) * (t >= 15.2);
}

/* ---- driver ----------------------------------------------------------- */

#define MAX_PUSH 4096
#define MAX_BEATS 1024
static double push_t[MAX_PUSH * 2];
static float  push_bpm[MAX_PUSH * 2];
static int    npush;
static double beats[MAX_BEATS];
static double beat_now[MAX_BEATS]; /* now_s of the push that emitted each beat */
static int    nbeats;

/* Feed secs of sig through beat_feed and tempo_push the way the VLC glue
 * does: caller blocks of blk frames (0: random 64..4096, seeded), cut into
 * chunks of at most d.window frames and at 30 fps video-frame boundaries. */
static void drive(unsigned rate, unsigned ch, double secs, sig_fn sig, unsigned blk)
{
    beat_detector_t d;
    beat_init(&d, rate);
    double ws = (double)d.window / rate;
    tempo_t *t = tempo_new((float)ws);
    CHECK(t != NULL);
    if (!t) return;

    unsigned long total = (unsigned long)(secs * rate), pos = 0, next_vframe = 0;
    float *buf = malloc(sizeof(float) * 4096 * ch);
    npush = nbeats = 0;
    rng_state = 12345;
    while (pos < total) {
        unsigned want = blk ? blk : 64 + rng() % 4033;
        unsigned n_blk = total - pos < want ? (unsigned)(total - pos) : want;
        for (unsigned i = 0; i < n_blk; i++) {
            float v = sig((double)(pos + i) / rate);
            for (unsigned c = 0; c < ch; c++) buf[i * ch + c] = v;
        }
        for (unsigned off = 0; off < n_blk; ) {
            unsigned long frame_at = next_vframe * rate / 30;
            unsigned n = n_blk - off;
            if (frame_at > pos && frame_at - pos < n)
                n = (unsigned)(frame_at - pos);
            if (n > d.window)
                n = d.window;
            unsigned before = d.windows;
            beat_feed(&d, buf + (size_t)off * ch, n, ch);
            CHECK(d.windows - before <= 1);
            if (d.windows != before) {
                double now = d.windows * ws, bt = -1;
                if (tempo_push(t, d.last_energy, d.last_kick, now, &bt)) {
                    CHECK(bt > now - ws - 1e-9 && bt <= now + 1e-9);
                    if (nbeats < MAX_BEATS) {
                        beat_now[nbeats] = now;
                        beats[nbeats++] = bt;
                    }
                }
                if (npush < MAX_PUSH * 2) {
                    push_t[npush] = now;
                    push_bpm[npush++] = tempo_bpm(t);
                }
            }
            off += n;
            pos += n;
            if (pos >= frame_at) next_vframe++;
        }
    }
    free(buf);
    tempo_free(t);
}

/* bpm reported by the last push at or before time s. */
static float bpm_at(double s)
{
    float b = 0;
    for (int i = 0; i < npush && push_t[i] <= s; i++) b = push_bpm[i];
    return b;
}

/* Largest |beat - nearest onset| over beats after `from` s; onsets are
 * origin + k*period. Also counts those beats. */
static double phase_err(double from, double origin, double period, int *count)
{
    double worst = 0;
    int c = 0;
    for (int i = 0; i < nbeats; i++) {
        if (beats[i] <= from) continue;
        double k = floor((beats[i] - origin) / period + 0.5);
        double e = fabs(beats[i] - (origin + k * period));
        if (e > worst) worst = e;
        c++;
    }
    if (count) *count = c;
    return worst;
}

static int before_ok(double s)
{
    for (int i = 0; i < npush && push_t[i] < s; i++)
        if (push_bpm[i] != 0) return 0;
    return 1;
}

/* ---- tests ------------------------------------------------------------ */

static void test_tempo_steady(void)
{
    const double bpms[] = { 90, 120, 150 };
    const unsigned rates[] = { 44100, 48000 };
    for (unsigned r = 0; r < 2; r++)
        for (unsigned b = 0; b < 3; b++) {
            g_bpm = bpms[b];
            drive(rates[r], 2, 12, s_kicks, 1024);
            float b5 = bpm_at(5.1), b12 = bpm_at(12);
            printf("  %u Hz %3.0f BPM: %.2f at 5.1 s, %.2f at 12 s\n", rates[r], bpms[b], b5, b12);
            CHECK(before_ok(5.0 - 1e-3));
            CHECK(fabs(b5 - bpms[b]) <= 1.5);
            CHECK(fabs(b12 - bpms[b]) <= 1.5);
        }
}

static void test_tempo_syncopated(void)
{
    g_bpm = 120;
    drive(44100, 2, 12, s_syncopated, 1024);
    float b = bpm_at(12);
    printf("  %.2f BPM at 12 s\n", b);
    CHECK(fabs(b - 120) <= 1.5);
}

static void test_tempo_change(void)
{
    drive(44100, 2, 40, s_change, 1024);
    float b = bpm_at(40);
    float lo = 1e9f, hi = 0;
    for (int i = 0; i < npush; i++)
        if (push_bpm[i] != 0) {
            if (push_bpm[i] < lo) lo = push_bpm[i];
            if (push_bpm[i] > hi) hi = push_bpm[i];
        }
    printf("  %.2f BPM at 40 s, reported range %.2f..%.2f\n", b, lo, hi);
    CHECK(fabs(b - 140) <= 1.5);
    CHECK(lo >= 110 && hi <= 150);
}

static void test_tempo_phase(void)
{
    g_bpm = 120;
    drive(44100, 2, 30, s_kicks, 1024);
    int n;
    double e = phase_err(10, 0, 0.5, &n);
    printf("  %d beats after 10 s, worst phase error %.1f ms\n", n, e * 1000);
    CHECK(n >= 38 && n <= 41);
    CHECK(e <= 0.030);
}

static void test_tempo_block_sizes(void)
{
    static const unsigned blks[] = { 1024, 1152, 576, 4096, 0 };
    g_bpm = 120;
    for (unsigned i = 0; i < sizeof blks / sizeof *blks; i++) {
        drive(44100, 2, 20, s_kicks, blks[i]);
        int n;
        double e = phase_err(10, 0, 0.5, &n);
        float b = bpm_at(20);
        printf("  block %4u: %.2f BPM, %d beats after 10 s, worst phase %.1f ms\n",
               blks[i], b, n, e * 1000);
        CHECK(fabs(b - 120) <= 1.5);
        CHECK(n >= 18 && n <= 21);
        CHECK(e <= 0.030);
    }
}

static void test_tempo_silence(void)
{
    drive(44100, 2, 25, s_gap, 1024);
    /* The kicks resume with an onset at exactly 13.0 s, and a beat locked
     * to it may land a hair before 13.0; a beat within the 30 ms phase
     * tolerance of that onset is the resumed beat, not one in the gap. */
    int in_gap = 0, resumed = 0, first = -1;
    for (int i = 0; i < nbeats; i++) {
        if (beats[i] >= 11.0 && beats[i] < 13.0 - 0.030) in_gap++;
        if (beats[i] >= 13.0 - 0.030 && beats[i] <= 14.0) {
            if (!resumed++) first = i;
        }
    }
    if (first >= 0)
        printf("  first resumed beat %.4f s, emitted at now_s %.4f\n", beats[first], beat_now[first]);
    CHECK(first >= 0 && beat_now[first] >= 13.0);
    float lo = 1e9f, hi = 0;
    for (int i = 0; i < npush; i++)
        if (push_t[i] >= 5.0) {
            if (push_bpm[i] < lo) lo = push_bpm[i];
            if (push_bpm[i] > hi) hi = push_bpm[i];
        }
    printf("  %d beats in the gap, %d in 13..14 s, bpm %.2f..%.2f after 5 s\n",
           in_gap, resumed, lo, hi);
    CHECK(in_gap == 0);
    CHECK(resumed >= 1);
    CHECK(lo >= 118.5 && hi <= 121.5);
}

static void test_tempo_out_of_range_folds(void)
{
    const double bpms[] = { 200, 50 };
    for (unsigned b = 0; b < 2; b++) {
        g_bpm = bpms[b];
        drive(44100, 2, 20, s_kicks, 1024);
        float lo = 1e9f, hi = 0;
        for (int i = 0; i < npush; i++)
            if (push_t[i] >= 5.0) {
                if (push_bpm[i] < lo) lo = push_bpm[i];
                if (push_bpm[i] > hi) hi = push_bpm[i];
            }
        printf("  %3.0f BPM kicks: reported %.2f..%.2f\n", bpms[b], lo, hi);
        CHECK(lo >= 98.5 && hi <= 101.5);
    }
}

static void test_tempo_no_bass_no_beats(void)
{
    drive(44100, 2, 20, s_hats, 1024);
    printf("  bpm %.2f, %d beats\n", bpm_at(20), nbeats);
    CHECK(bpm_at(20) == 0);
    CHECK(nbeats == 0);
}

static void test_tempo_phase_shift_relocks(void)
{
    drive(44100, 2, 30, s_shifted, 1024);
    int n;
    double e = phase_err(21, 15.2, 0.5, &n);
    printf("  %d beats after 21 s, worst phase error %.1f ms\n", n, e * 1000);
    CHECK(n >= 17 && n <= 19);
    CHECK(e <= 0.030);
}

static void test_tempo_offbeat_bass(void)
{
    drive(44100, 2, 40, s_offbeat_bass, 1024);
    int n;
    double e = phase_err(6, 0, 0.5, &n);
    printf("  %.2f BPM, %d beats after 6 s, worst phase error %.1f ms\n", bpm_at(40), n, e * 1000);
    CHECK(fabs(bpm_at(40) - 120) <= 1.5);
    CHECK(n >= 66 && n <= 69);
    CHECK(e <= 0.030);
}

static void test_tempo_first_estimate_retries(void)
{
    drive(44100, 2, 16, s_late_bass, 1024);
    double first = -1;
    for (int i = 0; i < npush; i++)
        if (push_bpm[i] != 0) { first = push_t[i]; break; }
    printf("  first bpm at %.2f s: %.2f; %.2f at 13 s\n", first, bpm_at(first), bpm_at(13));
    CHECK(first > 0 && first <= 13.0);
    CHECK(fabs(bpm_at(13) - 120) <= 1.5);
}

static void test_tempo_free_null(void) { tempo_free(NULL); CHECK(1); }

#define RUN(t) do { int before = failures; t(); printf("%s %s\n", failures == before ? "ok  " : "FAIL", #t); } while (0)

int main(void)
{
    RUN(test_tempo_steady);
    RUN(test_tempo_syncopated);
    RUN(test_tempo_change);
    RUN(test_tempo_phase);
    RUN(test_tempo_block_sizes);
    RUN(test_tempo_silence);
    RUN(test_tempo_out_of_range_folds);
    RUN(test_tempo_no_bass_no_beats);
    RUN(test_tempo_phase_shift_relocks);
    RUN(test_tempo_offbeat_bass);
    RUN(test_tempo_first_estimate_retries);
    RUN(test_tempo_free_null);
    return failures ? 1 : 0;
}
