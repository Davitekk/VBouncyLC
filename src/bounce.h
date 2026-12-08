#ifndef BOUNCE_H
#define BOUNCE_H

typedef struct { float lp; float avg; float cooldown_s; unsigned rate; } beat_detector_t;
void  beat_init(beat_detector_t *d, unsigned rate);
/* Interleaved float32 samples. Returns 0 if no beat, else strength in (0, 2]. */
float beat_feed(beat_detector_t *d, const float *samples, unsigned frames, unsigned channels);

/* y px above floor (>=0); squash 1 = rest, >1 tall/thin, <1 short/wide */
typedef struct { float y, vy, squash, vsquash; } cone_phys_t;
void phys_init(cone_phys_t *p);
void phys_kick(cone_phys_t *p, float strength);
void phys_step(cone_phys_t *p, float dt);

#endif
