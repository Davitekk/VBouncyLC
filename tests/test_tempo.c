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

/* 120 BPM with a 15 s section at 100 BPM from 30 s. */
static float s_bridge(double t)
{
    if (t < 30) return kick_wave(fmod(t, 0.5));
    if (t < 45) return kick_wave(fmod(t - 30, 0.6));
    return kick_wave(fmod(t - 45, 0.5));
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
/* A seek at 15 s to a spot g_seek_off s into the beat; s_seek_bass adds
 * offbeat bass. */
static double g_seek_off;
static float s_seek(double t)
{
    return t < 15 ? kick_wave(fmod(t, 0.5)) : kick_wave(fmod(t - 15 - g_seek_off + 1, 0.5));
}
static float s_seek_bass(double t)
{
    return t < 15 ? s_offbeat_bass(t) : s_offbeat_bass(t - 15 - g_seek_off + 1);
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

/* ---- event-list signals (after the review harness) -------------------- */

/* A pitch-swept kick, a noisy snare and noise hi-hats as in real drums. */
static unsigned long long ev_seed, noise_seed;
static double ev_rand(void)    /* building the event lists */
{
    ev_seed = ev_seed * 6364136223846793005ull + 1442695040888963407ull;
    return (double)((ev_seed >> 11) & ((1ull << 53) - 1)) / (double)(1ull << 53);
}
static double noise(void)      /* noise inside the signal, in [-1, 1) */
{
    noise_seed = noise_seed * 6364136223846793005ull + 1442695040888963407ull;
    return 2 * (double)((noise_seed >> 11) & ((1ull << 53) - 1)) / (double)(1ull << 53) - 1;
}
static double drum_kick(double tau, double amp)
{
    return tau >= 0 && tau < 0.15 ? amp * sin(TAU * (50 + 60 * exp(-20 * tau)) * tau) * exp(-18 * tau) : 0;
}
static double drum_snare(double tau)
{
    return tau >= 0 && tau < 0.15 ? (0.4 * sin(TAU * 190 * tau) + 0.5 * noise()) * exp(-25 * tau) : 0;
}
static double drum_hat(double tau)
{
    return tau >= 0 && tau < 0.05 ? 0.2 * noise() * exp(-60 * tau) : 0;
}
/* A 130 Hz syllable, 0.1 s long, loudness varying from one to the next. */
static double syllable(double tau, double at)
{
    return tau >= 0 && tau < 0.1
        ? 0.5 * sin(TAU * 130 * tau) * sin(TAU * tau / 0.2) * (0.6 + 0.4 * sin(TAU * 3 * at)) : 0;
}

#define MAX_EV 4096
enum { EV_KICK, EV_SNARE, EV_SYLLABLE };
static double ev_t[MAX_EV];
static float  ev_a[MAX_EV];
static int    ev_kind[MAX_EV], ev_n, ev_i;
static double truth[MAX_EV];   /* the music's real beats */
static int    ntruth;
static int    ev_hats;         /* hi-hats every 1/8 s */
static double ev_pad_until;    /* quiet 80 Hz pad before this time */
static double ev_drone;        /* level of a steady 98 Hz drone */

static void ev_reset(unsigned long long seed)
{
    ev_seed = seed;
    ev_n = ntruth = 0;
    ev_hats = 1;
    ev_pad_until = 0;
    ev_drone = 0;
}
static void ev_add(double t, int kind, float amp)
{
    if (ev_n < MAX_EV) { ev_t[ev_n] = t; ev_kind[ev_n] = kind; ev_a[ev_n++] = amp; }
}
/* Events may be slightly out of order (jitter, syncopation): sort them. */
static void ev_sort(void)
{
    for (int i = 1; i < ev_n; i++)
        for (int j = i; j > 0 && ev_t[j] < ev_t[j - 1]; j--) {
            double t = ev_t[j]; ev_t[j] = ev_t[j - 1]; ev_t[j - 1] = t;
            float a = ev_a[j]; ev_a[j] = ev_a[j - 1]; ev_a[j - 1] = a;
            int k = ev_kind[j]; ev_kind[j] = ev_kind[j - 1]; ev_kind[j - 1] = k;
        }
}

static float s_events(double t)
{
    if (t == 0) { ev_i = 0; noise_seed = 99; }
    while (ev_i < ev_n && ev_t[ev_i] < t - 0.2) ev_i++;
    double v = 0;
    for (int i = ev_i; i < ev_n && ev_t[i] <= t; i++) {
        double tau = t - ev_t[i];
        if (ev_kind[i] == EV_KICK) v += drum_kick(tau, ev_a[i]);
        else if (ev_kind[i] == EV_SNARE) v += drum_snare(tau);
        else v += syllable(tau, ev_t[i]);
    }
    if (ev_hats) v += drum_hat(fmod(t, 0.125));
    if (t < ev_pad_until) v += 0.05 * sin(TAU * 80 * t) * (0.7 + 0.3 * sin(TAU * 0.2 * t));
    v += ev_drone * sin(TAU * 98 * t);
    return (float)v;
}

/* Brown noise: leaky-integrated white noise, all rumble and no beat. */
static float s_brown(double t)
{
    static double b;
    if (t == 0) { b = 0; noise_seed = 7; }
    b = 0.995 * b + 0.05 * noise();
    return (float)b;
}

/* ---- driver ----------------------------------------------------------- */

#define MAX_PUSH 4096
#define MAX_BEATS 1024
static double push_t[MAX_PUSH * 2];
static float  push_bpm[MAX_PUSH * 2];
static int    push_warm[MAX_PUSH * 2]; /* tempo_warming_up after each push */
static int    npush;
static double beats[MAX_BEATS];
static double beat_now[MAX_BEATS]; /* now_s of the push that emitted each beat */
static int    nbeats;

/* Feed secs of sig through beat_feed and tempo_push the way the VLC glue
 * does: caller blocks of blk frames (0: random 64..4096, seeded), cut into
 * chunks of at most d.window frames and at 30 fps video-frame boundaries. */
static double g_seek_at = -1; /* drive() calls tempo_seek at this audio time */
static double g_every = 2;    /* drive() passes this to tempo_set_interval */
static int g_song;            /* drive() passes this to tempo_set_song_mode */
static void drive(unsigned rate, unsigned ch, double secs, sig_fn sig, unsigned blk)
{
    beat_detector_t d;
    beat_init(&d, rate);
    double ws = (double)d.window / rate;
    tempo_t *t = tempo_new((float)ws);
    CHECK(t != NULL);
    if (!t) return;
    tempo_set_interval(t, g_every);
    tempo_set_song_mode(t, g_song);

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
                if (g_seek_at >= 0 && now >= g_seek_at) {
                    tempo_seek(t);
                    g_seek_at = -1;
                }
                if (tempo_push(t, d.last_energy, d.last_kick, now, &bt)) {
                    CHECK(bt > now - ws - 1e-9 && bt <= now + 1e-9);
                    if (nbeats < MAX_BEATS) {
                        beat_now[nbeats] = now;
                        beats[nbeats++] = bt;
                    }
                }
                if (npush < MAX_PUSH * 2) {
                    push_t[npush] = now;
                    push_warm[npush] = tempo_warming_up(t);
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

/* |beat - nearest real beat| over beats after `from` s: mean and max. */
static double truth_err(double from, double *mean, int *count)
{
    double worst = 0, sum = 0;
    int c = 0;
    for (int i = 0; i < nbeats; i++) {
        if (beats[i] <= from) continue;
        double best = 1e9;
        for (int j = 0; j < ntruth; j++)
            if (fabs(beats[i] - truth[j]) < best) best = fabs(beats[i] - truth[j]);
        if (best > worst) worst = best;
        sum += best;
        c++;
    }
    if (mean) *mean = c ? sum / c : 0;
    if (count) *count = c;
    return worst;
}

/* Largest reported bpm over the whole run (0 if never any). */
static float bpm_max(void)
{
    float hi = 0;
    for (int i = 0; i < npush; i++)
        if (push_bpm[i] > hi) hi = push_bpm[i];
    return hi;
}

/* Time of the last push still warming up (-1 if none), and whether warm-up
 * ever came back after it first ended. */
static double warm_end(int *came_back)
{
    double last = -1;
    int ended = 0, back = 0;
    for (int i = 0; i < npush; i++) {
        if (push_warm[i]) {
            last = push_t[i];
            if (ended) back = 1;
        } else {
            ended = 1;
        }
    }
    if (came_back) *came_back = back;
    return last;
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

/* No beat in the music: no tempo, no beats. */
static void test_tempo_brown_noise(void)
{
    drive(44100, 2, 30, s_brown, 1024);
    int back;
    double w = warm_end(&back);
    printf("  max bpm %.2f, %d beats, warm-up over at %.2f s%s\n", bpm_max(), nbeats, w,
           back ? " but came back" : "");
    CHECK(bpm_max() == 0);
    CHECK(nbeats == 0);
    CHECK(push_warm[0] == 1);
    CHECK(w > 5 && w <= 15 && !back);
}

/* Speech: 130 Hz syllables, irregular, 3-6 per second, with pauses. */
static void test_tempo_speech(void)
{
    ev_reset(11);
    ev_hats = 0;
    for (double t = 0; t < 30; ) {
        ev_add(t, EV_SYLLABLE, 1);
        t += 0.12 + 0.25 * ev_rand();
        if (ev_rand() < 0.1) t += 0.6 * ev_rand();
    }
    drive(44100, 2, 30, s_events, 1024);
    int back;
    double w = warm_end(&back);
    printf("  %d syllables: max bpm %.2f, %d beats, warm-up over at %.2f s%s\n", ev_n,
           bpm_max(), nbeats, w, back ? " but came back" : "");
    CHECK(bpm_max() == 0);
    CHECK(nbeats == 0);
    CHECK(w > 5 && w <= 15 && !back);
}

/* Classical-like: bass notes of random loudness at random times over a drone. */
static void test_tempo_random_notes(void)
{
    ev_reset(7);
    ev_drone = 0.1;
    for (double t = 0; t < 30; t += 0.3 + 1.5 * ev_rand())
        ev_add(t, EV_KICK, (float)(0.2 + 0.5 * ev_rand()));
    drive(44100, 2, 30, s_events, 1024);
    printf("  %d notes: max bpm %.2f, %d beats\n", ev_n, bpm_max(), nbeats);
    CHECK(bpm_max() == 0);
    CHECK(nbeats == 0);
}

/* 12 s of a quiet, slowly swelling 80 Hz pad, then 124 BPM kicks: no tempo
 * from the pad, then 124 within 8 s of the drop and locked to the kicks. */
static void test_tempo_pad_intro(void)
{
    ev_reset(7);
    ev_pad_until = 12;
    for (double t = 12; t < 30; t += 60.0 / 124) {
        ev_add(t, EV_KICK, 0.8f);
        truth[ntruth++] = t;
    }
    drive(44100, 2, 30, s_events, 1024);
    float lo = 1e9f, hi = 0;
    for (int i = 0; i < npush; i++)
        if (push_bpm[i] != 0) {
            if (push_bpm[i] < lo) lo = push_bpm[i];
            if (push_bpm[i] > hi) hi = push_bpm[i];
        }
    int n;
    double mean, e = truth_err(20, &mean, &n);
    int pad_beats = 0;
    for (int i = 0; i < nbeats; i++)
        if (beats[i] < 12) pad_beats++;
    printf("  bpm %.2f at 20 s, reported %.2f..%.2f, %d beats in the pad, "
           "%d after 20 s: mean %.1f ms, worst %.1f ms\n",
           bpm_at(20), lo, hi, pad_beats, n, mean * 1000, e * 1000);
    CHECK(before_ok(12));
    CHECK(pad_beats == 0);
    CHECK(fabs(bpm_at(20) - 124) <= 1.5);
    CHECK(lo >= 120 && hi <= 128);
    CHECK(n >= 19);
    CHECK(e <= 0.030);
}

/* A live drummer drifting 100 -> 108 BPM over 2 min, +-10 ms timing jitter. */
static void test_tempo_drift(void)
{
    ev_reset(7);
    int b = 0;
    for (double t = 0; t < 120; b++) {
        truth[ntruth++] = t;
        ev_add(t + (ev_rand() - 0.5) * 0.02, EV_KICK, (float)(0.5 + 0.4 * ev_rand()));
        if (b % 2 == 1) ev_add(t, EV_SNARE, 1);
        t += 60 / (100 + 8 * t / 120);
    }
    ev_sort();
    drive(44100, 2, 120, s_events, 1024);
    float lo = 1e9f, hi = 0;
    for (int i = 0; i < npush; i++)
        if (push_bpm[i] != 0) {
            if (push_bpm[i] < lo) lo = push_bpm[i];
            if (push_bpm[i] > hi) hi = push_bpm[i];
        }
    int n, real = 0;
    for (int i = 0; i < ntruth; i++)
        if (truth[i] > 15) real++;
    double mean, e = truth_err(15, &mean, &n);
    printf("  %d beats after 15 s (%d in the music): mean %.1f ms, worst %.1f ms; "
           "bpm %.2f..%.2f, %.2f at 120 s\n", n, real, mean * 1000, e * 1000, lo, hi, bpm_at(120));
    CHECK(n >= real - 2 && n <= real + 1);
    CHECK(mean <= 0.020);
    CHECK(e <= 0.050);
    CHECK(lo >= 95 && hi <= 113);
}

/* 174 BPM drum'n'bass: kicks on 1 and the "and" of 3, snares on 2 and 4.
 * Read at 87 or 174 BPM, the grid must hold its phase: no jumps onto the
 * syncopated kick. Also without snares and with both kicks equally loud,
 * where either kick makes as good a grid: it must pick one and keep it. */
static void dnb_run(unsigned rate, int snares, float sync_amp)
{
    ev_reset(7);
    double p = 60.0 / 174;
    int b = 0;
    for (double t = 0; t < 60; t += p, b++) {
        truth[ntruth++] = t;
        if (b % 4 == 0) ev_add(t, EV_KICK, 0.9f);
        if (b % 4 == 2) ev_add(t + p / 2, EV_KICK, sync_amp);
        if (snares && b % 2 == 1) ev_add(t, EV_SNARE, 1);
    }
    ev_sort();
    drive(rate, 2, 60, s_events, 1024);
    double first = -1;
    for (int i = 0; i < npush; i++)
        if (push_bpm[i] != 0) { first = push_t[i]; break; }
    int bad_bpm = 0, jumps = 0;
    double worst = 0;
    for (int i = 0; i < npush; i++)
        if (first >= 0 && push_t[i] >= first) {
            float x = push_bpm[i];
            if (!(fabsf(x - 87) <= 1.5f || fabsf(x - 174) <= 1.5f)) bad_bpm++;
        }
    for (int i = 1; i < nbeats; i++) {
        double dev = fabs(beats[i] - beats[i - 1] - 60.0 / bpm_at(beat_now[i]));
        if (dev > worst) worst = dev;
        if (dev > 0.030) jumps++;
    }
    int n;
    double mean, e = truth_err(first, &mean, &n);
    printf("  %u Hz, %s, kick 2 at %.1f: first bpm at %.2f s, %.2f at 60 s, %d off-tempo; "
           "%d beats, worst interval error %.1f ms, %d jumps; vs 174 grid mean %.1f, worst %.1f ms\n",
           rate, snares ? "snares" : "no snares", sync_amp, first, bpm_at(60), bad_bpm, nbeats,
           worst * 1000, jumps, mean * 1000, e * 1000);
    CHECK(first > 0 && first <= 8);
    CHECK(bad_bpm == 0);
    CHECK(nbeats >= 60);
    CHECK(jumps == 0);
}

static void test_tempo_dnb(void)
{
    dnb_run(44100, 1, 0.7f);
    dnb_run(48000, 1, 0.7f);
    dnb_run(48000, 1, 1.0f);
    dnb_run(44100, 0, 0.9f);
    dnb_run(48000, 0, 0.9f);
}

/* Clean kicks: warming up until the first estimate, then a tempo. */
static void test_tempo_warmup_until_tempo(void)
{
    g_bpm = 120;
    drive(44100, 2, 20, s_kicks, 1024);
    double first = -1;
    int bad = 0;
    for (int i = 0; i < npush; i++) {
        if (first < 0 && push_bpm[i] != 0) first = push_t[i];
        if (first < 0 && !push_warm[i]) bad++;           /* gave up too early */
        if (first >= 0 && (push_warm[i] || push_bpm[i] == 0)) bad++;
    }
    printf("  first bpm at %.2f s, %d pushes in the wrong state\n", first, bad);
    CHECK(first > 0 && first <= 5.1);
    CHECK(bad == 0);
}

/* Silence ends a "gave up" stretch: noise, 3 s silence, then kicks hop again
 * (warm-up restarts) and lock. */
static float s_noise_gap_kicks(double t)
{
    if (t < 20) return s_brown(t);
    if (t < 23) return 0;
    return kick_wave(fmod(t - 23, 0.5));
}

static void test_tempo_warmup_after_silence(void)
{
    drive(44100, 2, 35, s_noise_gap_kicks, 1024);
    int warm_noise_end = 1, warm_restart = 0;
    for (int i = 0; i < npush; i++) {
        if (push_t[i] > 18 && push_t[i] < 20 && push_warm[i]) warm_noise_end = 0;
        if (push_t[i] > 23 && push_t[i] < 24 && push_warm[i]) warm_restart = 1;
    }
    printf("  not warming at the end of the noise: %d, warming again after the gap: %d, "
           "bpm %.2f at 35 s\n", warm_noise_end, warm_restart, bpm_at(35));
    CHECK(warm_noise_end);
    CHECK(warm_restart);
    CHECK(fabs(bpm_at(35) - 120) <= 1.5);
}

/* After a seek the beat comes back within 3 s wherever it lands in the beat,
 * the tempo is kept throughout, and offbeat bass does not win the refit. */
static void test_tempo_seek(void)
{
    sig_fn sigs[] = { s_seek, s_seek_bass };
    for (int k = 0; k < 2; k++)
        for (int i = 1; i <= 19; i += 2) {
            g_seek_off = 0.5 * i / 20;
            g_seek_at = 15;
            drive(44100, 2, 30, sigs[k], 1024);
            int n;
            double e = phase_err(18, 15 + g_seek_off, 0.5, &n);
            float lo = 1e9f;
            for (int j = 0; j < npush; j++)
                if (push_t[j] > 8 && push_bpm[j] < lo) lo = push_bpm[j];
            printf("  %s offset %.3f: %d beats after 18 s, worst %.1f ms, min bpm %.1f\n",
                   k ? "bass" : "kick", g_seek_off, n, e * 1000, lo);
            CHECK(n >= 23 && n <= 25);
            CHECK(e <= 0.030);
            CHECK(lo > 115);
        }
}

/* The estimate interval: 0.1 s follows a tempo change within seconds and
 * stays steady and on the beat; 60 s keeps the first tempo for a minute. */
static void test_tempo_interval(void)
{
    g_every = 0.1;
    drive(44100, 2, 40, s_change, 1024);
    double first140 = -1;
    for (int i = 0; i < npush; i++)
        if (push_t[i] > 20 && fabs(push_bpm[i] - 140) <= 1.5) { first140 = push_t[i]; break; }
    float lo = 1e9f, hi = 0;
    for (int i = 0; i < npush; i++)
        if (push_t[i] > 6 && push_t[i] < 20) {
            if (push_bpm[i] < lo) lo = push_bpm[i];
            if (push_bpm[i] > hi) hi = push_bpm[i];
        }
    int n;
    double e = phase_err(32, 20, 60.0 / 140, &n);
    printf("  every 0.1 s: 120 held as %.2f..%.2f, 140 from %.2f s, %d beats after 32 s, worst %.1f ms\n",
           lo, hi, first140, n, e * 1000);
    CHECK(lo >= 118.5 && hi <= 121.5);
    CHECK(first140 > 20 && first140 < 28);
    CHECK(fabs(bpm_at(40) - 140) <= 1.5);
    CHECK(e <= 0.030);

    g_every = 60;
    drive(44100, 2, 40, s_change, 1024);
    printf("  every 60 s: %.2f BPM at 19 s, %.2f at 40 s\n", bpm_at(19), bpm_at(40));
    CHECK(fabs(bpm_at(19) - 120) <= 1.5);
    CHECK(bpm_at(40) < 130); /* no estimate since ~6 s: the change is not taken yet */

    g_every = 1e9;                        /* clamped to 60 */
    drive(44100, 2, 12, s_kicks, 1024);
    CHECK(fabs(bpm_at(12) - 120) <= 1.5);
    g_every = 2;
}

/* Whole-song mode keeps the tempo the song has had most: a short section at
 * another tempo does not move it, and a lasting change wins once it has
 * been heard for longer than the old tempo. */
static void test_tempo_song_mode(void)
{
    g_song = 1;
    drive(44100, 2, 60, s_bridge, 1024);
    float lo = 1e9f, hi = 0;
    for (int i = 0; i < npush; i++)
        if (push_t[i] > 6) {
            if (push_bpm[i] < lo) lo = push_bpm[i];
            if (push_bpm[i] > hi) hi = push_bpm[i];
        }
    int n;
    double e = phase_err(52, 45, 0.5, &n);
    printf("  bridge: song mode held %.2f..%.2f, %d beats after 52 s, worst %.1f ms\n",
           lo, hi, n, e * 1000);
    CHECK(lo >= 118.5 && hi <= 121.5);
    CHECK(e <= 0.030);

    drive(44100, 2, 80, s_change, 1024);
    double first140 = -1;
    for (int i = 0; i < npush; i++)
        if (fabs(push_bpm[i] - 140) <= 1.5) { first140 = push_t[i]; break; }
    printf("  120 -> 140 at 20 s: song mode %.2f at 40 s, 140 from %.1f s, %.2f at 80 s\n",
           bpm_at(40), first140, bpm_at(80));
    CHECK(fabs(bpm_at(40) - 120) <= 1.5);
    CHECK(first140 > 40 && first140 < 60);
    CHECK(fabs(bpm_at(80) - 140) <= 1.5);

    g_song = 0;                           /* the normal mode follows the bridge */
    drive(44100, 2, 60, s_bridge, 1024);
    printf("  bridge, normal mode: %.2f at 44 s\n", bpm_at(44));
    CHECK(fabs(bpm_at(44) - 100) <= 2);
}

/* Kicks, then 18 s of loud sound without a beat (a breakdown, a soft outro),
 * then kicks again: the tempo is kept and the cone keeps hopping through it.
 * It used to be dropped after ~10 s, stopping the cone for good. */
static float s_breakdown(double t)
{
    if (t < 30) return kick_wave(fmod(t, 0.5));
    if (t < 48) return s_brown(t);
    return kick_wave(fmod(t, 0.5));
}
static void test_tempo_keeps_through_breakdown(void)
{
    s_brown(0);
    drive(44100, 2, 60, s_breakdown, 1024);
    float lo = 1e9f;
    for (int i = 0; i < npush; i++)
        if (push_t[i] > 6 && push_bpm[i] < lo) lo = push_bpm[i];
    int in_break = 0;
    for (int i = 0; i < nbeats; i++)
        if (beats[i] > 31 && beats[i] < 48) in_break++;
    int n;
    double e = phase_err(52, 0, 0.5, &n);
    printf("  lowest bpm after 6 s %.2f, %d beats in the breakdown, %d after 52 s, worst %.1f ms\n",
           lo, in_break, n, e * 1000);
    CHECK(lo >= 115);
    CHECK(in_break >= 30);
    CHECK(n >= 15 && e <= 0.030);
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
    RUN(test_tempo_brown_noise);
    RUN(test_tempo_speech);
    RUN(test_tempo_random_notes);
    RUN(test_tempo_pad_intro);
    RUN(test_tempo_drift);
    RUN(test_tempo_dnb);
    RUN(test_tempo_warmup_until_tempo);
    RUN(test_tempo_warmup_after_silence);
    RUN(test_tempo_seek);
    RUN(test_tempo_interval);
    RUN(test_tempo_song_mode);
    RUN(test_tempo_keeps_through_breakdown);
    RUN(test_tempo_free_null);
    return failures ? 1 : 0;
}
