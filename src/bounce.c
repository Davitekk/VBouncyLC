#include "bounce.h"
#include <math.h>
#include <stddef.h>

#define TWO_PI 6.28318530717958647692f

void beat_init(beat_detector_t *d, unsigned rate)
{
    d->lp = 0;
    d->avg = 0;
    d->cooldown_s = 0;
    d->rate = rate ? rate : 44100;
}

float beat_feed(beat_detector_t *d, const float *samples, unsigned frames, unsigned channels)
{
    if (!samples || frames == 0 || channels == 0)
        return 0;

    float a = 1.f - expf(-TWO_PI * 150.f / (float)d->rate);
    float lp = d->lp, sum = 0;
    for (unsigned i = 0; i < frames; i++) {
        float s = 0;
        for (unsigned c = 0; c < channels; c++)
            s += samples[(size_t)i * channels + c];
        lp += a * (s / (float)channels - lp);
        sum += lp * lp;
    }
    float energy = sum / (float)frames;
    if (!isfinite(energy)) {
        /* One NaN/inf sample would otherwise poison lp/avg forever. */
        d->lp = 0;
        d->avg = 0;
        return 0;
    }
    d->lp = lp;

    float dt = (float)frames / (float)d->rate;
    d->cooldown_s -= dt;

    float strength = 0;
    if (energy > 1.4f * d->avg && energy > 1e-3f && d->cooldown_s <= 0) {
        strength = energy / (d->avg + 1e-9f) - 1.f;
        if (strength > 2.f) strength = 2.f;
        d->cooldown_s = 0.15f;
    }

    d->avg += (energy - d->avg) * (1.f - expf(-dt / 1.f));
    return strength;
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
