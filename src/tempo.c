/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "tempo.h"
#include "bounce.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TEMPO_BUF_S     10.0   /* s of onset envelope kept */
#define TEMPO_FIRST_S    5.0   /* first estimate after this much audio */
#define TEMPO_EVERY_S    2.0   /* then one tempo estimate per this much audio (default) ... */
#define PHASE_EVERY_S   10.0   /* ... but a full-buffer phase refit only this often: the
                                  buffer must mostly hold the current phase to judge it */
#define TEMPO_RETRY_S    1.0   /* until the first estimate succeeds, retry this often */
#define TEMPO_MIN_SPAN_S 3.5   /* onsets must span this much audio to estimate */
#define TEMPO_MIN_BPM   60.f
#define TEMPO_MAX_BPM  180.f
#define TEMPO_STEADY     0.04f /* +-4 %: blend, confirm, or ignore as x2 / x1/2 */
#define TEMPO_BLEND      0.3f  /* weight of a new estimate within +-4 % */
#define TEMPO_SILENCE_S  1.0   /* no beats or estimates after this long below the floor */
#define TEMPO_WARMUP_S  10.0   /* sound without a tempo for this long: no more warm-up */
#define TEMPO_REWARM_S   2.0   /* sound after this long a silence starts a new warm-up
                                  and a fresh envelope for estimates */
#define TEMPO_FLUX_MIN   0.15f /* log-energy rises below this are wobble, not onsets ... */
#define TEMPO_FLUX_MAX   2.5f  /* ... and above this are capped (sound after silence) */
#define TEMPO_CONF_LOCK  0.6f  /* periodicity score / envelope power to take a tempo ... */
#define TEMPO_CONF_KEEP  0.4f  /* ... and to keep it (noise, speech, random notes: < 0.55) */
#define SONG_BIN      0.25f  /* whole-song mode: tempo tally in steps of this many BPM */
#define SONG_BINS     481    /* 60..180 BPM */
#define TEMPO_DROP_S    10.0   /* weak estimates in a row for about this long (at least 2): no tempo */
#define NUDGE_WINDOW     0.15  /* a kick this close (in periods) to a beat ... */
#define NUDGE_GAIN       0.2   /* ... moves the grid this far toward it ... */
#define NUDGE_FREQ       0.025 /* ... and lengthens the period by this times the miss */
#define RELOCK_KICKS     4     /* this many kicks in a row off the grid: refit phase */
#define SUBDIV_TOL       0.06  /* kicks this close to 1/4, 1/2, 3/4 period are not off-grid */
#define PHASE_REFINE     0.125f/* a refit keeps the phase within +-this many periods ... */
#define PHASE_SWITCH     1.3f  /* ... unless another fits this much better, twice in a row */
#define PHASE_TIE        0.8f  /* a fresh fit this close to the half-beat grid is a tie */
#define PHASE_AGREE      0.08  /* two candidate phases this close (in periods) agree */
#define KERNEL_W         2.f   /* envelope steps; onsets this close count toward a grid point */
#define FINE_SPAN       40     /* fine period search: +-4 % ... */
#define FINE_STEP        0.001f/* ... in 0.1 % steps */
#define PHASE_STEP       0.25f /* envelope steps between tried grid offsets */
#define SEEK_RELOCK_S    2.5   /* after a seek, refit the phase on this much new audio */

struct tempo {
    float  ws;          /* window duration, s */
    int    cap;         /* ring size: TEMPO_BUF_S of windows */
    int    head;        /* next ring slot to write */
    int    filled;
    float *ring;        /* onset envelope */
    float *eng;         /* window energies, same slots as ring */
    float *lin;         /* scratch: ring unrolled, oldest first */
    float *elin;        /* scratch: eng unrolled the same way */
    float *x;           /* scratch: smoothed, mean-removed envelope */
    int   *on_i;        /* scratch: indices of positive envelope values */
    float *on_e;        /* scratch: their values */
    float  e_prev;      /* previous window energy */
    double last_now;    /* now_s of the previous push */
    double last_loud;   /* now_s of the last window above the floor */
    double nolock_s;    /* audio time without a tempo since the sound started */
    double sound_start; /* now_s when sound last started after TEMPO_REWARM_S of silence */
    double next_est;    /* audio time of the next estimate */
    double every;       /* s between estimates once a tempo is held */
    int    max_misses;  /* weak estimates in a row that drop the tempo */
    float  bpm;         /* live tempo, 60 / period; 0 if no tempo */
    float  est_bpm;     /* tempo set by the last estimate; nudges stay within +-4 % */
    float  pending;     /* an unconfirmed big change, 0 if none */
    int    misses;      /* consecutive estimates without confidence */
    int    fresh;       /* tempo just taken: confirm it after TEMPO_RETRY_S or drop it */
    double period;      /* grid period in s, 0 if no tempo yet */
    int    have_grid;   /* next_beat holds a fitted phase */
    double next_beat;   /* next grid beat, s */
    double last_emit;   /* last emitted beat, s */
    int    off_kicks;   /* consecutive kicks off the grid */
    int    have_cand;   /* the last refit preferred another phase ... */
    double cand;        /* ... this far (in periods, [0, 1)) after the grid */
    double relock_at;   /* after a seek: refit the phase at this audio time, 0 if none */
    double next_phase;  /* audio time of the next full-buffer phase refit */
    int    song;        /* whole-song mode: use the most common estimate so far */
    float  song_n[SONG_BINS];   /* confident estimates per tempo step ... */
    double song_sum[SONG_BINS]; /* ... and their sum, for the exact value */
};

/* The flux of an onset lands in the window that ends after it, on average
 * half a window late; beat times are moved back by that much. */
static double latency(const tempo_t *t) { return 0.5 * t->ws; }

void tempo_set_song_mode(tempo_t *t, int on)
{
    if (t)
        t->song = !!on;
}

/* Count a confident estimate and return the song's most common tempo so
 * far: the busiest tempo step with its two neighbours, as their mean. */
static float song_tempo(tempo_t *t, float est)
{
    int k = (int)lroundf((est - TEMPO_MIN_BPM) / SONG_BIN);
    if (k < 0) k = 0;
    if (k >= SONG_BINS) k = SONG_BINS - 1;
    t->song_n[k] += 1;
    t->song_sum[k] += est;
    int best = k;
    float best_n = 0;
    for (int i = 0; i < SONG_BINS; i++) {
        float c = t->song_n[i] + (i > 0 ? t->song_n[i - 1] : 0)
                + (i + 1 < SONG_BINS ? t->song_n[i + 1] : 0);
        if (c > best_n) { best_n = c; best = i; }
    }
    double n = 0, sum = 0;
    for (int i = best - 1; i <= best + 1; i++)
        if (i >= 0 && i < SONG_BINS) { n += t->song_n[i]; sum += t->song_sum[i]; }
    return n > 0 ? (float)(sum / n) : est;
}

void tempo_set_interval(tempo_t *t, double every_s)
{
    if (!t)
        return;
    if (!(every_s >= 0.1)) every_s = 0.1; /* also catches NaN */
    if (every_s > 60) every_s = 60;
    t->every = every_s;
    t->max_misses = (int)ceil(TEMPO_DROP_S / every_s - 1e-9);
    if (t->max_misses < 2) t->max_misses = 2;
}

tempo_t *tempo_new(float window_s)
{
    if (!(window_s >= 0.005f && window_s <= 0.1f))
        return NULL;
    tempo_t *t = calloc(1, sizeof(*t));
    if (!t)
        return NULL;
    t->ws = window_s;
    t->cap = (int)(TEMPO_BUF_S / window_s + 0.5);
    t->ring = calloc((size_t)t->cap, sizeof(float));
    t->eng = calloc((size_t)t->cap, sizeof(float));
    t->lin = calloc((size_t)t->cap, sizeof(float));
    t->elin = calloc((size_t)t->cap, sizeof(float));
    t->x = calloc((size_t)t->cap, sizeof(float));
    t->on_i = calloc((size_t)t->cap, sizeof(int));
    t->on_e = calloc((size_t)t->cap, sizeof(float));
    if (!t->ring || !t->eng || !t->lin || !t->elin || !t->x || !t->on_i || !t->on_e) {
        tempo_free(t);
        return NULL;
    }
    t->last_now = -1e9;
    t->last_loud = -1e9;
    t->last_emit = -1e9;
    t->next_est = TEMPO_FIRST_S;
    tempo_set_interval(t, TEMPO_EVERY_S);
    return t;
}

void tempo_free(tempo_t *t)
{
    if (!t)
        return;
    free(t->ring);
    free(t->eng);
    free(t->lin);
    free(t->elin);
    free(t->x);
    free(t->on_i);
    free(t->on_e);
    free(t);
}

float tempo_bpm(const tempo_t *t) { return t ? t->bpm : 0; }

int tempo_warming_up(const tempo_t *t)
{
    return t && t->bpm == 0 && t->nolock_s < TEMPO_WARMUP_S;
}

/* Vertex offset in (-0.5, 0.5) of the parabola through (-1,a) (0,b) (1,c). */
static float parabolic(float a, float b, float c)
{
    float den = a - 2.f * b + c;
    if (den >= 0)
        return 0;
    float x = 0.5f * (a - c) / den;
    return x > 0.5f ? 0.5f : x < -0.5f ? -0.5f : x;
}

/* Collect the positive envelope values among lin[from..n-1]. */
static int onsets(tempo_t *t, int from, int n)
{
    int m = 0;
    for (int i = from; i < n; i++)
        if (t->lin[i] > 0) {
            t->on_i[m] = i;
            t->on_e[m++] = t->lin[i];
        }
    return m;
}

/* Summed envelope near a grid of period p (steps) at offset phi. */
static float grid_score(const tempo_t *t, int m, float p, float phi)
{
    float s = 0;
    for (int k = 0; k < m; k++) {
        float x = (float)t->on_i[k] - phi;
        x -= p * floorf(x / p);
        float d = x < p - x ? x : p - x;
        if (d < KERNEL_W) {
            float u = 1.f - (d / KERNEL_W) * (d / KERNEL_W);
            s += t->on_e[k] * u * u;
        }
    }
    return s;
}

/* Best grid offset in [lo, lo + width) for period p, refined parabolically,
 * returned in [0, p). Returns its score. */
static float fit_phase_in(const tempo_t *t, int m, float p, float lo, float width,
                          float *phi_out)
{
    int steps = (int)(width / PHASE_STEP);
    if (steps < 3) steps = 3;
    float h = width / (float)steps;
    int best = 0;
    float bs = -1;
    for (int j = 0; j < steps; j++) {
        float s = grid_score(t, m, p, lo + (float)j * h);
        if (s > bs) { bs = s; best = j; }
    }
    float a = grid_score(t, m, p, lo + (float)(best - 1) * h);
    float c = grid_score(t, m, p, lo + (float)(best + 1) * h);
    float phi = lo + ((float)best + parabolic(a, bs, c)) * h;
    phi -= p * floorf(phi / p);
    *phi_out = phi;
    return bs;
}

static float fit_phase(const tempo_t *t, int m, float p, float *phi_out)
{
    return fit_phase_in(t, m, p, 0, p, phi_out);
}

/* Unbiased autocorrelation of the mean-removed envelope lin[0..n-1]. */
static float acf(const float *x, int n, int lag)
{
    if (lag >= n)
        return 0;
    float s = 0;
    for (int i = 0; i + lag < n; i++)
        s += x[i] * x[i + lag];
    return s / (float)(n - lag);
}

/* Tempo in BPM from the envelope lin[0..n-1] (mean already removed into x),
 * or 0 if there is too little to go on. *conf is the periodicity score over
 * the envelope power: high for a beat, low for noise, speech or random notes. */
static float estimate_bpm(tempo_t *t, float *x, int n, float *conf)
{
    float fps = 1.f / t->ws;
    int lmin = (int)floorf(60.f * fps / TEMPO_MAX_BPM);
    int lmax = (int)ceilf(60.f * fps / TEMPO_MIN_BPM);
    if (lmin < 2 || 2 * (lmax + 1) >= n)
        return 0;

    /* Score lag L by r(L) + r(2L), so a tempo whose beats fall on every
     * other grid point (a 50 BPM song read as 100) still scores, weighted
     * by a log-Gaussian centred on 120 BPM so double/half lose ties. */
    float sc[256];  /* lmax <= 200 for window_s >= 5 ms */
    if (lmax - lmin + 3 > (int)(sizeof sc / sizeof *sc))
        return 0;
    for (int l = lmin - 1; l <= lmax + 1; l++) {
        float bpm = 60.f * fps / (float)l;
        float g = log2f(bpm / 120.f);
        sc[l - lmin + 1] = (acf(x, n, l) + acf(x, n, 2 * l)) * expf(-0.5f * g * g);
    }
    int best = lmin;
    for (int l = lmin; l <= lmax; l++)
        if (sc[l - lmin + 1] > sc[best - lmin + 1])
            best = l;
    float b = sc[best - lmin + 1];
    float r0 = acf(x, n, 0);
    if (!(r0 > 0))
        return 0;
    *conf = b / r0;
    float lag = (float)best + parabolic(sc[best - lmin], b, sc[best - lmin + 2]);

    /* Fine period: the grid that best covers the onsets, within +-4 %. */
    int m = onsets(t, 0, n);
    if (m < 4 || (float)(t->on_i[m - 1] - t->on_i[0]) * t->ws < TEMPO_MIN_SPAN_S)
        return 0;
    float fs[2 * FINE_SPAN + 1];
    int fb = 0;
    for (int j = 0; j <= 2 * FINE_SPAN; j++) {
        float phi;
        fs[j] = fit_phase(t, m, lag * (1.f + FINE_STEP * (float)(j - FINE_SPAN)), &phi);
        if (fs[j] > fs[fb]) fb = j;
    }
    float jf = (float)fb;
    if (fb > 0 && fb < 2 * FINE_SPAN)
        jf += parabolic(fs[fb - 1], fs[fb], fs[fb + 1]);
    lag *= 1.f + FINE_STEP * (jf - FINE_SPAN);

    float bpm = 60.f * fps / lag;
    while (bpm > TEMPO_MAX_BPM) bpm *= 0.5f;
    while (bpm < TEMPO_MIN_BPM) bpm *= 2.f;
    return bpm;
}

static int near_ratio(float a, float b, float ratio)
{
    return fabsf(a - b * ratio) <= TEMPO_STEADY * b * ratio;
}

/* Unroll the ring into lin, oldest first; returns its length. */
static int unroll(tempo_t *t)
{
    int n = t->filled;
    for (int i = 0; i < n; i++) {
        int k = (t->head - n + i + t->cap) % t->cap;
        t->lin[i] = t->ring[k];
        t->elin[i] = t->eng[k];
    }
    return n;
}

/* Re-anchor the grid (period t->period) on the latest `span` envelope steps.
 * The phase near the current one (+-1/8 period) is kept and refined unless
 * the best phase overall fits PHASE_SWITCH times better on two refits in a
 * row that agree on it: kick + offbeat-bass music scores the offbeat grid
 * nearly as high as the beat grid, and syncopated kicks (drum'n'bass read at
 * half tempo) win single refits now and then. */
/* Summed peak energy just after each point of the grid (period p, offset phi)
 * in elin[from..n-1]: the louder of two grids is the one on the kicks. */
static float grid_energy(const tempo_t *t, int from, int n, float p, float phi)
{
    float s = 0;
    for (double g = phi + p * ceil((from - phi) / p); g < n; g += p) {
        int c = (int)floor(g + 0.5), hi = c + 2 < n ? c + 2 : n - 1;
        float e = 0;
        for (int i = c - 1 > from ? c - 1 : from; i <= hi; i++)
            if (t->elin[i] > e) e = t->elin[i];
        s += e;
    }
    return s;
}

static void lock_phase(tempo_t *t, int n, int span, double now_s)
{
    float p = (float)(t->period / t->ws);
    if (span > n) span = n;
    int m = onsets(t, n - span, n);
    if (m < 2)
        return;
    float phi;
    float best = fit_phase(t, m, p, &phi);
    if (t->have_grid) {
        /* Envelope index of the current next_beat, then its grid offset. */
        double ic = (n - 1) - (now_s - latency(t) - t->next_beat) / t->ws;
        float cur = (float)(ic - p * floor(ic / p)), phi_cur;
        float here = fit_phase_in(t, m, p, cur - PHASE_REFINE * p, 2.f * PHASE_REFINE * p,
                                  &phi_cur);
        if (!(here > 0))
            phi_cur = cur; /* nothing near the grid: keep it as it is */
        if (best > PHASE_SWITCH * here) {
            double rel = (phi - cur) / p;
            rel -= floor(rel);
            double gap = fabs(rel - t->cand);
            if (gap > 0.5) gap = 1 - gap;
            if (t->have_cand && gap <= PHASE_AGREE) {
                t->have_cand = 0;           /* second refit agrees: switch */
            } else {
                t->have_cand = 1;
                t->cand = rel;
                phi = phi_cur;
            }
        } else {
            t->have_cand = 0;
            phi = phi_cur;
        }
    } else {
        /* No grid to stay near. When the half-beat grid fits the onsets
         * about as well (a kick and an offbeat bass note look alike there),
         * take whichever of the two lands on more energy: the kicks. */
        float alt = phi + 0.5f * p;
        if (alt >= p) alt -= p;
        if (grid_score(t, m, p, alt) >= PHASE_TIE * best &&
            grid_energy(t, n - span, n, p, alt) > grid_energy(t, n - span, n, p, phi))
            phi = alt;
        t->have_cand = 0;
    }
    /* Latest grid point at or before the newest window. */
    double g = phi + p * floor((n - 1 - phi) / p);
    double anchor = now_s - (n - 1 - g) * t->ws - latency(t);
    double nb = anchor + t->period * ceil((t->last_now - anchor) / t->period + 1e-9);
    if (nb <= t->last_now)
        nb += t->period;
    while (nb < t->last_emit + 0.5 * t->period)
        nb += t->period;
    t->next_beat = nb;
    t->have_grid = 1;
}

static void estimate(tempo_t *t, double now_s)
{
    /* Nothing to estimate in silence (the tempo is kept). Otherwise use only
     * the envelope since the sound started: a long run of zeros from a
     * silence would bias every autocorrelation lag and fake confidence. */
    if (now_s - t->last_loud > TEMPO_SILENCE_S)
        return;
    int n = unroll(t);
    int keep = (int)((now_s - t->sound_start) / t->ws) + 1;
    if (keep < n) {
        memmove(t->lin, t->lin + (n - keep), sizeof(float) * (size_t)keep);
        memmove(t->elin, t->elin + (n - keep), sizeof(float) * (size_t)keep);
        n = keep;
    }
    float mean = 0;
    for (int i = 0; i < n; i++) mean += t->lin[i];
    mean /= (float)(n ? n : 1);
    if (!(mean > 0))
        return;
    float *x = t->x;
    /* Smooth with a 5-tap binomial so an onset period that is not a whole
     * number of windows still gives one autocorrelation peak, not two
     * half-height ones on the neighbouring lags. */
    static const float k5[5] = { 1, 4, 6, 4, 1 };
    for (int i = 0; i < n; i++) {
        float s = 0, w = 0;
        for (int j = -2; j <= 2; j++)
            if (i + j >= 0 && i + j < n) {
                s += k5[j + 2] * t->lin[i + j];
                w += k5[j + 2];
            }
        x[i] = s / w - mean;
    }
    float conf = 0;
    float est = estimate_bpm(t, x, n, &conf);
    if (!(est > 0))
        return;
    /* No clear beat. Without a tempo the estimate is simply retried; a tempo
     * that keeps failing (the music became speech, noise...) is dropped. */
    if (t->bpm == 0 && !(conf >= TEMPO_CONF_LOCK))
        return;
    /* A tempo just taken must be confirmed by a second confident estimate. */
    if (!(conf >= (t->fresh ? TEMPO_CONF_LOCK : TEMPO_CONF_KEEP))) {
        if (t->fresh || ++t->misses >= t->max_misses) {
            t->bpm = t->est_bpm = 0;
            t->nolock_s = TEMPO_WARMUP_S; /* the beat went away: no warm-up */
            t->period = 0;
            t->pending = 0;
            t->have_grid = 0;
            t->have_cand = 0;
            t->misses = 0;
            t->fresh = 0;
        }
        return;
    }
    /* The current tempo failed its last estimate: a confident new one
     * replaces it straight away. */
    int weak = t->misses > 0 && conf >= TEMPO_CONF_LOCK;
    t->misses = 0;
    t->fresh = 0;
    if (t->song)
        est = song_tempo(t, est); /* the song's most common tempo stands in for this one */

    if (t->bpm == 0) {
        t->bpm = est;
        t->pending = 0;
        t->fresh = 1;
    } else if (near_ratio(est, t->bpm, 1.f)) {
        t->bpm = t->song ? est : (1.f - TEMPO_BLEND) * t->bpm + TEMPO_BLEND * est;
        t->pending = 0;
    } else if (near_ratio(est, t->bpm, 2.f) || near_ratio(est, t->bpm, 0.5f)) {
        t->pending = 0; /* octave error: ignore */
    } else if (weak || (t->pending > 0 && near_ratio(est, t->pending, 1.f))) {
        t->bpm = est;   /* confirmed tempo change: the old phase means nothing */
        t->pending = 0;
        t->fresh = weak;
        t->have_grid = 0;
    } else {
        t->pending = est;
    }

    t->est_bpm = t->bpm;
    t->period = 60.0 / t->bpm;
    if (!t->have_grid || now_s >= t->next_phase) {
        lock_phase(t, n, n, now_s);
        t->next_phase = now_s + PHASE_EVERY_S;
    }
    t->off_kicks = 0;
}

/* A detector kick near a predicted beat pulls the grid toward it and adjusts
 * the period a little (so a drifting live tempo is followed between
 * estimates); a run of kicks off the grid (a seek, a phase jump) refits the
 * phase. A kick on the half beat pulls toward that half beat (drum'n'bass
 * read at half tempo has its main kick there); one on a quarter beat
 * (syncopation) counts as neither. */
static void nudge(tempo_t *t, double now_s)
{
    double tk = now_s - latency(t);
    double b1 = t->next_beat, b0 = b1 - t->period;
    double d = fabs(tk - b0) < fabs(tk - b1) ? tk - b0 : tk - b1;
    double f = (tk - b0) / t->period;
    f -= floor(f);
    if (fabs(f - 0.5) <= SUBDIV_TOL)
        d = (f - 0.5) * t->period; /* on the half beat: as good a reference */
    if (fabs(d) <= NUDGE_WINDOW * t->period) {
        t->next_beat += NUDGE_GAIN * d;
        double base = 60.0 / t->est_bpm;
        double p = t->period + NUDGE_FREQ * d;
        double lo = base * (1 - TEMPO_STEADY), hi = base * (1 + TEMPO_STEADY);
        t->period = p < lo ? lo : p > hi ? hi : p;
        t->bpm = (float)(60.0 / t->period);
        t->off_kicks = 0;
    } else if (fabs(f - 0.5) <= SUBDIV_TOL || fabs(f - 0.25) <= SUBDIV_TOL ||
               fabs(f - 0.75) <= SUBDIV_TOL) {
        /* syncopated kick: leave the count alone */
    } else if (++t->off_kicks >= RELOCK_KICKS) {
        int n = unroll(t);
        lock_phase(t, n, (int)((RELOCK_KICKS - 0.5) * t->period / t->ws), now_s);
        t->off_kicks = 0;
        t->next_phase = now_s + PHASE_EVERY_S;
    }
}

void tempo_seek(tempo_t *t)
{
    if (!t)
        return;
    /* The old envelope and phase describe audio from before the seek. */
    t->filled = t->head = 0;
    t->sound_start = t->last_now;
    t->have_grid = t->have_cand = 0;
    t->off_kicks = 0;
    t->relock_at = t->last_now + SEEK_RELOCK_S;
    if (t->bpm == 0)
        t->nolock_s = 0; /* still looking for a tempo: warm up again */
    if (t->next_est < t->last_now + TEMPO_FIRST_S)
        t->next_est = t->last_now + TEMPO_FIRST_S;
}

int tempo_push(tempo_t *t, float energy, int kick, double now_s, double *beat_t)
{
    if (!t)
        return 0;
    if (!isfinite(energy) || energy < 0)
        energy = 0;

    int loud = energy >= BC_BEAT_FLOOR;
    float flux = 0;
    if (loud) {
        if (now_s - t->last_loud > TEMPO_REWARM_S) {
            t->nolock_s = 0;          /* sound starts (again) after silence */
            t->sound_start = now_s - t->ws;
        }
        flux = logf(energy + 1e-6f) - logf(t->e_prev + 1e-6f);
        if (flux < TEMPO_FLUX_MIN) flux = 0;
        if (flux > TEMPO_FLUX_MAX) flux = TEMPO_FLUX_MAX;
        t->last_loud = now_s;
    }
    /* Audio time without a tempo since the sound started, gaps shorter
     * than TEMPO_REWARM_S (between syllables, words) included. */
    if (t->bpm == 0 && now_s - t->last_loud <= TEMPO_REWARM_S && t->last_now > -1e8)
        t->nolock_s += now_s - t->last_now;
    t->e_prev = energy;
    t->ring[t->head] = flux;
    t->eng[t->head] = energy;
    t->head = (t->head + 1) % t->cap;
    if (t->filled < t->cap) t->filled++;

    if (now_s >= t->next_est) {
        estimate(t, now_s);
        double step = t->bpm > 0 && !t->fresh ? t->every : TEMPO_RETRY_S;
        while (t->next_est <= now_s) t->next_est += step;
    }
    if (t->relock_at > 0 && now_s >= t->relock_at) {
        t->relock_at = 0;
        if (t->period > 0)
            lock_phase(t, unroll(t), t->filled, now_s);
    }
    if (t->period > 0 && kick && t->relock_at == 0)
        nudge(t, now_s);

    int emitted = 0;
    if (t->period > 0) {
        int silent = now_s - t->last_loud > TEMPO_SILENCE_S;
        if (t->next_beat < t->last_now) /* catch up in O(1) after a jump */
            t->next_beat += t->period * floor((t->last_now - t->next_beat) / t->period);
        while (t->next_beat <= now_s) {
            if (!emitted && !silent && t->next_beat > t->last_now &&
                t->next_beat >= t->last_emit + 0.5 * t->period) {
                if (beat_t) *beat_t = t->next_beat;
                t->last_emit = t->next_beat;
                emitted = 1;
            }
            t->next_beat += t->period;
        }
    }
    t->last_now = now_s;
    return emitted;
}
