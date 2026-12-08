/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef TEMPO_H
#define TEMPO_H

/* Steady-tempo tracker fed by the v1 beat detector's windows. Pure C, no VLC.
 * It keeps a 10 s onset envelope (log bass-energy flux), estimates the tempo
 * after 5 s (retrying every 1 s until it succeeds) and then every 2 s, and
 * emits beats on a phase-locked grid. */
typedef struct tempo tempo_t;            /* opaque; tempo_new mallocs */
tempo_t *tempo_new(float window_s);      /* window_s = detector window duration in s,
                                            5..100 ms; NULL if out of range or no memory */
void     tempo_free(tempo_t *t);
/* Seconds of audio between tempo estimates once a tempo is held, 0.1..60
   (clamped; default 2). A tempo is dropped after weak estimates in a row for
   about 10 s (at least 2 of them). Call before the first tempo_push. */
void     tempo_set_interval(tempo_t *t, double every_s);
/* Whole-song mode (off by default): instead of the latest estimate, use the
   tempo the song has had most often so far, counted over every confident
   estimate since tempo_new (seeks included). Call before the first push. */
void     tempo_set_song_mode(tempo_t *t, int on);
/* One completed detector window ending at audio time now_s (s since start).
   Returns 1 and sets *beat_t if a grid beat falls in (prev now_s, now_s].
   now_s must not decrease between calls. */
int      tempo_push(tempo_t *t, float energy, int kick, double now_s, double *beat_t);
/* The audio jumped (a seek). Keeps the tempo but drops the beat phase and
   the onset history, and refits the phase on the next few seconds of audio. */
void     tempo_seek(tempo_t *t);
float    tempo_bpm(const tempo_t *t);    /* current grid tempo; 0 while there is none
                                            (before the first confident estimate, or
                                            after the beat is lost) */
/* 1 while there is no tempo yet but the tracker is still trying for its first
   one: less than 10 s of audio since the sound (above the detector floor)
   started, or started again after 2 s of silence. 0 once a tempo is found, and
   when the tracker gave up (sound without a steady beat: speech, noise) or
   dropped a tempo. Callers may hop on raw detector kicks only while it is 1. */
int      tempo_warming_up(const tempo_t *t);

#endif
