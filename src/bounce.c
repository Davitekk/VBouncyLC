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
    d->lp = lp;
    float energy = sum / (float)frames;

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

void phys_kick(cone_phys_t *p, float strength)
{
    p->vy = 500.f + 700.f * strength;
    p->vsquash += 2.f * strength;
}

void phys_step(cone_phys_t *p, float dt)
{
    if (dt > 0.1f) dt = 0.1f;
    if (dt <= 0) return;

    int airborne = p->y > 0 || p->vy > 0;
    if (airborne) {
        p->vy -= 2500.f * dt;
        p->y += p->vy * dt;
    }
    if (airborne && p->y <= 0) {
        if (p->vy < 0) p->vsquash -= 4.f;
        p->vy = 0;
        p->y = 0;
    } else if (p->y > 1000.f) {
        p->y = 1000.f;
    }

    p->vsquash += (-300.f * (p->squash - 1.f) - 12.f * p->vsquash) * dt;
    p->squash += p->vsquash * dt;
    if (p->squash < 0.5f) p->squash = 0.5f;
    if (p->squash > 1.6f) p->squash = 1.6f;
}
