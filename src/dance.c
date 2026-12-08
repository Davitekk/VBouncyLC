/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "dance.h"
#include <math.h>
#include <stdlib.h>

#define PI_F      3.14159265358979323846f
#define TILT_MAX  (15.f * PI_F / 180.f)
#define SQUASH_MIN 0.45f
#define SQUASH_TOP 1.7f

/* Squash spring: v1's soft, under-damped jiggle (k = 400, damping 10, the
 * constants of v1's removed physics step). Impulses are squash velocities (1/s), tuned for v1's range:
 * stretch peaks near 1.35 after take-off, squash dips near 0.57 on landing. */
#define SPRING     400.f
#define DAMPING     10.f
#define IMP_UP       9.f   /* stretch at take-off */
#define IMP_DOWN   -12.f   /* squash at landing */
#define SPRING_DT  (1.0 / 1000.0)

#define TAKEOFF    0.15    /* of the period: ground contact after the beat */
#define AIR_WINDOW 0.1     /* of the period: a beat this close to landing is taken */
#define REST_AFTER 0.5     /* s past the period with no beat: go rest */
#define REST_HOP   0.4     /* s, the hop back to C */

/* ---- layout ---- */

/* Pose extents around the base centre for squash s, tilt up to TILT_MAX:
 * w = W/s, h = H*s; a rotated rectangle reaches w/2*cos + h*sin sideways and
 * h*cos + w/2*sin upwards (cos <= 1 used as a bound). Both are convex in s,
 * so the worst case over [SQUASH_MIN, smax] is at an end. */
static float ext_side(float H, float W, float s) { return W / (2 * s) + H * s * sinf(TILT_MAX); }
static float ext_up(float H, float W, float s)   { return H * s + W / (2 * s) * sinf(TILT_MAX); }

static float room_side(const dance_layout_t *l, float smax)
{
    float e = fmaxf(ext_side(l->cone_h, l->cone_w, l->squash_min), ext_side(l->cone_h, l->cone_w, smax));
    return (l->cx - BC_MARGIN) - e;   /* frame is symmetric around cx */
}

static float room_up(const dance_layout_t *l, float smax)
{
    float e = fmaxf(ext_up(l->cone_h, l->cone_w, l->squash_min), ext_up(l->cone_h, l->cone_w, smax));
    return (l->cy - l->rise - BC_MARGIN) - e;
}

dance_layout_t dance_layout(float aspect, int size_pct, float intensity, int dance, float jelly)
{
    if (!(jelly >= 0.f)) jelly = 0.f;                              /* also catches NaN */
    if (jelly > 4.f) jelly = 4.f;
    if (!(aspect > 0.1f && aspect < 10.f)) aspect = 1.f;          /* also catches NaN */
    if (size_pct < 50) size_pct = 50;
    if (size_pct > 200) size_pct = 200;
    if (!(intensity >= 0.25f)) intensity = 0.25f;
    if (intensity > 10.f) intensity = 10.f;

    dance_layout_t l;
    l.cone_h = 0.13f * BC_FRAME_H * (float)size_pct / 100.f;
    l.cone_w = l.cone_h * aspect;
    l.cx = BC_FRAME_W / 2.f;
    l.cy = BC_FRAME_H / 2.f + l.cone_h / 2;
    l.spread = dance ? 2.f * l.cone_w * intensity : 0.f;
    l.rise = dance ? 0.5f * l.cone_h : 0.f;
    l.apex = 0.8f * l.cone_h * intensity;
    l.jelly = jelly;
    l.squash_min = jelly > 1.f ? fmaxf(0.25f, SQUASH_MIN - 0.07f * (jelly - 1.f)) : SQUASH_MIN;
    l.squash_max = jelly > 1.f ? fminf(2.5f, SQUASH_TOP + 0.3f * (jelly - 1.f)) : SQUASH_TOP;

    /* Fit guard, in order: spread, apex, then squash_max (not below 1).
     * The bottom edge is not checked: the lowest base is C at FRAME_H/2 + H/2 <= 0.63 FRAME_H,
     * and a fully squashed, tilted corner adds at most W/0.9*sin15 (~0.075 FRAME_H at size 200,
     * aspect 1), far above the bottom margin. */
    float rs = room_side(&l, l.squash_max);
    if (l.spread > rs) l.spread = rs > 0 ? rs : 0;
    float ru = room_up(&l, l.squash_max);
    if (l.apex > ru) l.apex = ru > 0 ? ru : 0;
    if (rs < 0 || ru < 0) {
        /* Both rooms shrink as smax grows (for smax >= 1): bisect the largest that fits. */
        float lo = 1.f, hi = l.squash_max;
        for (int i = 0; i < 30; i++) {
            float mid = 0.5f * (lo + hi);
            if (room_side(&l, mid) >= 0 && room_up(&l, mid) >= 0) lo = mid; else hi = mid;
        }
        l.squash_max = lo;
    }
    return l;
}

/* ---- choreography ---- */

enum { SPOT_C, SPOT_L, SPOT_R };
#define LOOP 4    /* C -> L, L -> C, C -> R, R -> C: one move per beat */
static const int loop_target[LOOP] = { SPOT_L, SPOT_C, SPOT_R, SPOT_C };

typedef struct {
    double t_off, t_land;
    int from, to;
    int airborne;       /* take-off impulse applied */
} hop_t;

#define QUEUE 16  /* beats may be scheduled ahead of the poses */

struct dance {
    dance_layout_t l;
    double now;
    float squash, vsquash;
    int spot;           /* where the cone stands (or last stood) */
    int idx;            /* loop index 0..LOOP-1 for the next move */
    hop_t q[QUEUE];     /* committed hops, in time order */
    int nq;
    int have_beat, resting;
    double rest_at;     /* last beat + its period + REST_AFTER */
    int mix;            /* pick V or in place at random for each loop */
    int vloop;          /* the current loop is a V */
    unsigned rng;       /* xorshift state, never 0 */
};

void dance_set_mix(dance_t *d, int on, unsigned seed)
{
    if (!d) return;
    d->mix = !!on;
    d->rng = seed ? seed : 0x9E3779B9u;
}

static unsigned next_rand(dance_t *d)
{
    unsigned x = d->rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return d->rng = x;
}

dance_t *dance_new(const dance_layout_t *l)
{
    dance_t *d = calloc(1, sizeof(*d));
    if (!d) return NULL;
    d->l = *l;
    d->squash = 1.f;
    d->spot = SPOT_C;
    d->resting = 1;
    return d;
}

void dance_free(dance_t *d)
{
    free(d);
}

static void spot_xy(const dance_t *d, int spot, float *x, float *y)
{
    *x = d->l.cx + (spot == SPOT_L ? -d->l.spread : spot == SPOT_R ? d->l.spread : 0.f);
    *y = d->l.cy - (spot == SPOT_C ? 0.f : d->l.rise);
}

static int push_hop(dance_t *d, double t_off, double t_land, int to)
{
    if (d->nq >= QUEUE) return 0;
    hop_t *h = &d->q[d->nq];
    h->from = d->nq ? d->q[d->nq - 1].to : d->spot;
    h->to = to;
    h->t_off = t_off;
    h->t_land = t_land;
    h->airborne = 0;
    d->nq++;
    return 1;
}

/* Rest: reset the loop and, if not at C, hop back to C starting at `at`. */
static void start_rest(dance_t *d, double at)
{
    int end = d->nq ? d->q[d->nq - 1].to : d->spot;
    d->resting = 1;
    d->idx = 0;
    if (end != SPOT_C)
        push_hop(d, at, at + REST_HOP, SPOT_C);
}

void dance_beat(dance_t *d, double t, double period)
{
    if (!d || !isfinite(t)) return;
    if (!(period > 0.05)) period = 0.05;   /* also catches NaN */
    if (period > 10.0) period = 10.0;

    /* A late beat whose landing would leave less than half a period of flight
     * is re-dated to now, so the cone never jumps along its arc. */
    if (t + period < d->now + 0.5 * period)
        t = d->now;

    /* The rest this beat comes after may not have been reached by dance_pose yet:
     * apply it first, so the loop still restarts from C. */
    if (d->have_beat && !d->resting) {
        double tr = d->nq ? fmax(d->rest_at, d->q[d->nq - 1].t_land) : d->rest_at;
        if (tr < d->now) tr = d->now;
        if (t >= tr)
            start_rest(d, tr);
    }

    d->have_beat = 1;
    d->resting = 0;
    d->rest_at = t + period + REST_AFTER;

    double last_land = d->nq ? d->q[d->nq - 1].t_land : -INFINITY;
    if (last_land > t + AIR_WINDOW * period)
        return;                           /* airborne: the current hop lands as planned */

    double t_off = t + TAKEOFF * period;
    if (t_off < last_land) t_off = last_land;
    if (t_off < d->now) t_off = d->now;
    int to = SPOT_C;
    if (d->l.spread > 0 || d->l.rise > 0) {
        /* Each loop starts and ends at C, so a mix switches style between loops. */
        if (d->mix && d->idx == 0)
            d->vloop = (next_rand(d) >> 7) & 1;
        if (!d->mix || d->vloop)
            to = loop_target[d->idx];
    }
    if (push_hop(d, t_off, t + period, to))
        d->idx = (d->idx + 1) % LOOP;
}

static void spring_to(dance_t *d, double t)
{
    double gap = t - d->now;
    if (gap <= 0) return;
    if (gap > 2.0) {                      /* long pause: the jiggle has died out */
        d->squash = 1.f;
        d->vsquash = 0;
        d->now = t;
        return;
    }
    while (d->now < t) {
        float dt = (float)(t - d->now < SPRING_DT ? t - d->now : SPRING_DT);
        float damp = DAMPING / fmaxf(d->l.jelly, 1.f); /* jelly: a longer wobble */
        d->vsquash += (-SPRING * (d->squash - 1.f) - damp * d->vsquash) * dt;
        d->squash += d->vsquash * dt;
        if (d->squash < d->l.squash_min) { d->squash = d->l.squash_min; if (d->vsquash < 0) d->vsquash = 0; }
        if (d->squash > d->l.squash_max) { d->squash = d->l.squash_max; if (d->vsquash > 0) d->vsquash = 0; }
        d->now += dt;
    }
    d->now = t;
}

/* Run events (take-offs, landings, the rest trigger) in time order up to t. */
static void advance(dance_t *d, double t)
{
    for (;;) {
        double te;
        int ev;
        if (d->nq) {
            hop_t *h = &d->q[0];
            ev = h->airborne ? 1 : 0;
            te = h->airborne ? h->t_land : h->t_off;
        } else if (d->have_beat && !d->resting) {
            ev = 2;
            te = d->rest_at;
        } else {
            break;
        }
        if (te > t) break;
        spring_to(d, te);
        double at = te > d->now ? te : d->now;
        if (ev == 0) {
            d->q[0].airborne = 1;
            d->vsquash += IMP_UP * d->l.jelly;
        } else if (ev == 1) {
            d->spot = d->q[0].to;
            d->vsquash += IMP_DOWN * d->l.jelly;
            d->nq--;
            for (int i = 0; i < d->nq; i++) d->q[i] = d->q[i + 1];
        } else {
            start_rest(d, at);
        }
    }
    spring_to(d, t);
}

dance_pose_t dance_pose(dance_t *d, double t)
{
    dance_pose_t p = { 0, 0, 0, 0, 0 };
    if (!d) return p;
    if (isfinite(t) && t > d->now) advance(d, t);

    float x, y;
    spot_xy(d, d->spot, &x, &y);
    p.angle = 0;
    if (d->nq && d->q[0].airborne) {
        const hop_t *h = &d->q[0];
        double dur = h->t_land - h->t_off;
        float u = dur > 0 ? (float)((d->now - h->t_off) / dur) : 1.f;
        if (u < 0) u = 0;
        if (u > 1) u = 1;
        float x0, y0, x1, y1;
        spot_xy(d, h->from, &x0, &y0);
        spot_xy(d, h->to, &x1, &y1);
        x = x0 + (x1 - x0) * u;
        /* Parabola through both ends, peak apex above the higher one (y down). */
        float peak = fminf(y0, y1) - d->l.apex;
        float r0 = sqrtf(y0 - peak), r1 = sqrtf(y1 - peak);
        if (r0 + r1 > 0) {
            float us = r0 / (r0 + r1);
            float c = (r0 + r1) * (r0 + r1);
            y = peak + c * (u - us) * (u - us);
        } else {
            y = y0;
        }
        if (x1 != x0)
            p.angle = TILT_MAX * (x1 > x0 ? 1.f : -1.f) * sinf(PI_F * u);
    }
    p.x = x;
    p.y = y;
    p.w = d->l.cone_w / d->squash;
    p.h = d->l.cone_h * d->squash;
    return p;
}
