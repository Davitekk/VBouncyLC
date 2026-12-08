/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "bounce.h"
#include <math.h>
#include <stddef.h>

#define TWO_PI 6.28318530717958647692f

#define BEAT_RATIO    1.4f   /* a beat is a window this much louder than avg */
#define BEAT_COOLDOWN 0.15f  /* s, at most ~6 beats per second */
/* avg follows a louder level faster than a quieter one, so a jump from a
 * quiet passage gives a couple of hops, not a second of them; 0.3 s still
 * keeps kicks over a busy bass line (0.2 s starts to miss some). */
#define BEAT_ATTACK_S  0.3f  /* s */
#define BEAT_RELEASE_S 1.f   /* s */

void beat_init(beat_detector_t *d, unsigned rate)
{
    d->rate = rate ? rate : 44100;
    d->lp = 0;
    d->avg = 0;
    d->cooldown_s = 0;
    d->settle_s = 0;
    d->sum = 0;
    d->count = 0;
    d->windows = 0;
    d->last_energy = 0;
    d->last_kick = 0;
    d->window = (unsigned)((float)d->rate * BC_BEAT_WINDOW_S + 0.5f);
    if (d->window == 0)
        d->window = 1;
}

/* One complete window: compare its energy with the running average. */
static float beat_window(beat_detector_t *d, float energy)
{
    float dt = (float)d->window / (float)d->rate;
    d->cooldown_s -= dt;

    float strength = 0;
    if (energy > BC_BEAT_FLOOR && d->avg < BC_BEAT_FLOOR && d->settle_s <= 0) {
        /* Sound starts after silence: one hop for the onset, then let avg
         * follow the level for a moment instead of climbing up from zero
         * (which would fire a hop every cooldown for a second or more). */
        if (d->cooldown_s <= 0) {
            strength = 2.f;
            d->cooldown_s = BEAT_COOLDOWN;
        }
        d->settle_s = BEAT_COOLDOWN;
    }
    if (d->settle_s > 0) {
        d->settle_s -= dt;
        d->avg = energy;
        return strength;
    }
    if (energy > BEAT_RATIO * d->avg && energy > BC_BEAT_FLOOR && d->cooldown_s <= 0) {
        strength = energy / d->avg - 1.f;
        if (strength > 2.f) strength = 2.f;
        d->cooldown_s = BEAT_COOLDOWN;
    }

    float tc = energy > d->avg ? BEAT_ATTACK_S : BEAT_RELEASE_S;
    d->avg += (energy - d->avg) * (1.f - expf(-dt / tc));
    return strength;
}

float beat_feed(beat_detector_t *d, const float *samples, unsigned frames, unsigned channels)
{
    if (!samples || frames == 0 || channels == 0)
        return 0;

    float a = 1.f - expf(-TWO_PI * 150.f / (float)d->rate);
    float lp = d->lp, best = 0;
    for (unsigned i = 0; i < frames; i++) {
        float s = 0;
        for (unsigned c = 0; c < channels; c++)
            s += samples[(size_t)i * channels + c];
        lp += a * (s / (float)channels - lp);
        d->sum += lp * lp;
        if (++d->count == d->window) {
            float energy = d->sum / (float)d->window;
            d->sum = 0;
            d->count = 0;
            d->windows++;
            d->last_energy = 0;
            d->last_kick = 0;
            if (!isfinite(energy)) {
                /* One NaN/inf sample would otherwise poison lp/avg forever. */
                lp = 0;
                d->avg = 0;
                continue;
            }
            float s2 = beat_window(d, energy);
            d->last_energy = energy;
            d->last_kick = s2 > 0;
            if (s2 > best) best = s2;
        }
    }
    if (!isfinite(lp) || !isfinite(d->sum)) {
        lp = 0;
        d->sum = 0;
        d->count = 0;
        d->avg = 0;
    }
    d->lp = lp;
    return best;
}

void phys_init(cone_phys_t *p)
{
    p->y = 0;
    p->vy = 0;
    p->squash = 1;
    p->vsquash = 0;
}

/* Cartoon tuning: snappy gravity so a hop fits inside one beat at 120 BPM,
 * a soft, under-damped squash spring for exaggerated jiggle, and a
 * squash-aware ceiling in phys_step so the stretched cone never leaves the
 * top of the frame (see the layout constants in bounce.h). */
#define GRAVITY      8000.f  /* px/s^2 */
#define MAX_HEIGHT    160.f  /* px, kicks never aim higher than this */
#define SPRING        400.f
#define DAMPING        10.f

_Static_assert(BC_CONE_H * BC_SQUASH_MAX + BC_TOP_MARGIN <= BC_FLOOR_Y,
               "fully stretched cone must fit on screen while standing");

void phys_kick(cone_phys_t *p, float strength)
{
    float v = 700.f + 350.f * strength;          /* strength 2: ~120 px up, 0.35 s airtime */
    float room = MAX_HEIGHT - p->y;
    if (room > 0) {          /* at/above the cap: leave vy alone, no hover */
        float vcap = sqrtf(2.f * GRAVITY * room);
        if (v > vcap) v = vcap;
        if (v > p->vy) p->vy = v;
    }
    p->vsquash += 6.f + 3.f * strength;          /* stretch tall on take-off */
}

void phys_step(cone_phys_t *p, float dt)
{
    if (dt > 0.1f) dt = 0.1f;
    if (dt <= 0) return;

    int airborne = p->y > 0 || p->vy > 0;
    if (airborne) {
        p->vy -= GRAVITY * dt;
        p->y += p->vy * dt;
    }
    if (airborne && p->y <= 0) {
        if (p->vy < 0) p->vsquash -= 8.f + 0.006f * -p->vy; /* splat on landing */
        p->vy = 0;
        p->y = 0;
    } else if (p->y > 1000.f) {
        p->y = 1000.f;
    }

    p->vsquash += (-SPRING * (p->squash - 1.f) - DAMPING * p->vsquash) * dt;
    p->squash += p->vsquash * dt;
    if (p->squash < BC_SQUASH_MIN) p->squash = BC_SQUASH_MIN;
    if (p->squash > BC_SQUASH_MAX) p->squash = BC_SQUASH_MAX;

    /* Squash-aware ceiling: keep the stretched tip on screen. */
    float ceiling = (float)(BC_FLOOR_Y - BC_TOP_MARGIN) - BC_CONE_H * p->squash;
    if (p->y > ceiling) {
        p->y = ceiling > 0 ? ceiling : 0;
        if (p->vy > 0) p->vy = 0;
    }
}
