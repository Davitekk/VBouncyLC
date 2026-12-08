/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef BOUNCE_H
#define BOUNCE_H

/* Bass energy is measured over fixed windows of BC_BEAT_WINDOW_S that carry
 * over between calls, so detection does not depend on the caller's block size. */
#define BC_BEAT_WINDOW_S (1024.f / 44100.f) /* ~23 ms, shorter than a 30 fps frame */
#define BC_BEAT_FLOOR    1e-3f /* window energy below this counts as silence */

typedef struct {
    float    lp;         /* low-pass filter state */
    float    avg;        /* running average window energy */
    float    cooldown_s; /* time until the next beat may fire */
    float    settle_s;   /* after an onset, avg tracks the level this long */
    float    sum;        /* sum of lp^2 over the current window */
    unsigned count;      /* frames in the current window */
    unsigned window;     /* frames per window */
    unsigned rate;
    unsigned windows;     /* completed windows so far */
    float    last_energy; /* mean lp^2 of the last completed window */
    int      last_kick;   /* 1 if that window fired a beat */
} beat_detector_t;
void  beat_init(beat_detector_t *d, unsigned rate);
/* Interleaved float32 samples, any block size. Returns 0 if no beat completed
 * in this call, else the strongest beat's strength in (0, 2]. Callers feeding
 * chunks of <= window frames see at most one completed window per call. */
float beat_feed(beat_detector_t *d, const float *samples, unsigned frames, unsigned channels);

/* Scene layout in frame pixels, shared by the physics and the renderer:
 * the cone's base sits at BC_FLOOR_Y - y and its height is BC_CONE_H * squash.
 * phys_step keeps BC_FLOOR_Y - y - BC_CONE_H * squash >= BC_TOP_MARGIN. */
#define BC_FLOOR_Y    430
#define BC_CONE_H     240
#define BC_TOP_MARGIN   8
#define BC_SQUASH_MIN 0.45f
#define BC_SQUASH_MAX 1.7f

/* y px above floor (>=0); squash 1 = rest, >1 tall/thin, <1 short/wide */
typedef struct { float y, vy, squash, vsquash; } cone_phys_t;
void phys_init(cone_phys_t *p);
void phys_kick(cone_phys_t *p, float strength);
void phys_step(cone_phys_t *p, float dt);

#endif
