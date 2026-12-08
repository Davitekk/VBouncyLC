/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef DANCE_H
#define DANCE_H

/* Layout and choreography in the 1440x1080 frame (y down). Pure C, no VLC.
 * The frame is large so VLC scales it down to the window, not up: a sharp cone. */
#define BC_FRAME_W 1440
#define BC_FRAME_H 1080
#define BC_MARGIN    8

typedef struct {
    float cone_h, cone_w;        /* resting visible size, px */
    float cx, cy;                /* C: base centre, px (y down) */
    float spread, rise, apex;    /* after fit guard */
    float squash_max;            /* after fit guard, >= 1.0 (1.7 at jelly 1) */
    float squash_min;            /* 0.45 at jelly <= 1, lower above */
    float jelly;                 /* squash-spring amplifier, 0..4 */
} dance_layout_t;
/* aspect = W/H of the visible cone. dance == 0: spread = rise = 0 (every hop in place at C).
 * The fit guard keeps every pose within BC_MARGIN of the frame by shrinking spread,
 * then apex, then squash_max; it never changes cone_h/cone_w. */
/* jelly ("Jelly Physics Amplifier", 0..4, 1 = normal): scales the take-off and landing
 * kicks of the squash spring, lowers its damping above 1 (longer wobble) and widens its
 * range; 0 is a rigid cone. */
dance_layout_t dance_layout(float aspect /* W/H */, int size_pct, float intensity, int dance,
                            float jelly);

typedef struct { float x, y, w, h, angle; } dance_pose_t; /* base centre px, drawn size px, radians: <0 leans left */
typedef struct dance dance_t;     /* opaque */
dance_t *dance_new(const dance_layout_t *l);
void     dance_free(dance_t *d);
/* Mix (off by default; needs a layout made with dance = 1): each 4-beat loop is,
 * at random, a V or four hops in place at C. seed picks the sequence. */
void     dance_set_mix(dance_t *d, int on, unsigned seed);
void     dance_beat(dance_t *d, double t, double period); /* beat at audio time t; period = expected gap to next */
dance_pose_t dance_pose(dance_t *d, double t);           /* advances internal state to t (t non-decreasing) */

#endif
