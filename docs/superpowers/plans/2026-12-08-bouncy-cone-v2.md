# Bouncy Cone v2 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Tempo-locked V-dance for the Bouncy Cone VLC plugin: a steady BPM tracker, keyframed hops C→L→L→C→R→R→C that land on the beat, a small centred cone on black, and three settings (intensity, size, dance on/off; dance off by default).

**Architecture:** Two new pure-C units with no VLC dependency, each unit-tested:
- `tempo.c` turns the existing detector's per-window bass energy into a steady beat grid.
- `dance.c` turns beat events into a pose: position, size and tilt.

`draw.c` gains a rotated bilinear blit plus image prep: alpha-crop and box downscale. The VLC glue wires these together and reads the two options. v1's gravity physics, floor shadow and nearest-neighbour blit are deleted.

**Tech Stack:** C11 (gnu11), VLC 3.0 plugin headers, GNU make, assert-style tests (existing `CHECK` harness).

**Spec:** `docs/superpowers/specs/2026-12-08-bouncy-cone-v2-design.md`, which builds on `docs/superpowers/specs/2026-12-08-bouncy-cone-design.md`.

## Global Constraints

- VLC 3.x only. Plugin is `libbouncycone_plugin.so`, shortcut `bouncycone`, shortname "Bouncy Cone". There are no new dependencies beyond the VLC plugin headers and libc/libm.
- Never stall VLC's audio thread. `DoWork` stays duplicate + queue + return.
- Frame: RGB32 640×480, pixels `0x00RRGGBB`. Background is black `0x000000`.
- Default cone: visible height `H = 0.13 × 480 × size/100`, centred in the frame at rest.
- Options:
  - `bouncycone-intensity`, float 0.25–2.0, default 1.0, label "Bounce intensity".
  - `bouncycone-size`, integer 50–200, default 100, label "Cone size (%)".
  - `bouncycone-dance`, bool, default **off**, label "Dance left and right". Off = every beat is an in-place hop at C (no tilt); on = the V loop.
  - Both are read once at Open and clamped in code.
- Tempo:
  - Range 60–180 BPM.
  - First estimate after 5 s of audio, then every 10 s.
  - A new estimate within ±4 % is blended 70 % old / 30 % new.
  - A bigger change is accepted only when 2 consecutive estimates agree within ±4 %.
  - An estimate at exactly ×2 or ×½ (±4 %) is ignored.
  - Accuracy target ±1.5 BPM.
- Phase: between estimates, a detector kick within ±15 % of a period from a predicted beat nudges the phase 20 % toward it.
- Silence: bass below the v1 floor (1e-3) for more than 1 s → no beats. The tempo is kept.
- Dance:
  - 6-beat loop C→L, L (in place), L→C, C→R, R (in place), R→C.
  - Side spots are `±2·W·intensity` horizontally and `0.5·H` higher than C. Apex is `0.8·H·intensity` above the higher endpoint.
  - Tilt follows travel, up to ±15°, and is 0 when bouncing in place.
  - Landing is exactly on the beat. Take-off is 15 % of the period after the beat.
- Fit guard: the whole cone (stretch, tilt, apex) stays within an 8 px margin. Shrink spread, then apex, then max stretch; never the resting cone.
- Squash and stretch scale about the base centre, and tilt pivots at the base centre. `H` and `W` are measured on the alpha-cropped icon.
- Settings apply at the next Open, not live. Loop beat 1 is just the first beat after start or rest (no bar detection).

## Review Focus

1. **Songs outside 60–180 BPM** (a 200 BPM drum'n'bass, a 50 BPM ballad) should settle on the in-range half or double and stay steady. Test: `test_tempo_out_of_range_folds` (Task 1).
2. **Music with no bass** (hi-hats only, speech) should not make the cone dance wildly: no tempo, no beats. Test: `test_tempo_no_bass_no_beats` (Task 1).
3. **A seek or phase shift mid-song** should re-lock to the new phase within a few seconds. Test: `test_tempo_phase_shift_relocks` (Task 1).
4. **The fallback cone's different shape**, combined with extreme settings, must still keep everything on screen. Test: `test_layout_fit_extremes`, which covers aspect 0.8 and 1.0 (Task 2).
5. **A beat that arrives while the cone is still in the air** (tempo speeding up, irregular warm-up beats) must not make the cone teleport. Test: `test_dance_continuous` (Task 2).

---

## File Structure

```
src/bounce.h/.c   v1 detector; gains BC_BEAT_FLOOR export + per-window energy outputs; phys_* removed (Task 4)
src/tempo.h/.c    NEW tempo tracker (Task 1)
src/dance.h/.c    NEW layout + choreography + squash spring (Task 2)
src/draw.h/.c     + draw_blit_rotated, image_crop_alpha, image_downscale_box; - draw_shadow, draw_blit_scaled (Task 3)
src/bouncycone.c  glue: options, wiring, black bg (Task 4)
tests/test_tempo.c, tests/test_dance.c   NEW; tests/test_draw.c, tests/test_bounce.c updated
Makefile, README.md
```

---

### Task 1: Tempo tracker

**Files:**
- Create: `src/tempo.h`, `src/tempo.c`, `tests/test_tempo.c`
- Modify: `src/bounce.h`, `src/bounce.c`, `Makefile` (add `build/test_tempo` to `test`)

**Interfaces:**
- Produces, in `src/bounce.h`:
  - `#define BC_BEAT_FLOOR 1e-3f`. This replaces the private `BEAT_FLOOR`; `bounce.c` uses the public one.
  - New `beat_detector_t` fields:
    - `unsigned windows` is incremented each time a window completes.
    - `float last_energy` is that window's mean lp² energy.
    - `int last_kick` is 1 if that window fired a beat.
  - Callers feeding chunks of ≤ `window` frames see at most one completed window per call.
- Produces, in `src/tempo.h`:
  ```c
  typedef struct tempo tempo_t;            /* opaque; tempo_new mallocs */
  tempo_t *tempo_new(float window_s);      /* window_s = detector window duration in s */
  void     tempo_free(tempo_t *t);
  /* One completed detector window ending at audio time now_s (s since start).
     Returns 1 and sets *beat_t if a grid beat falls in (prev now_s, now_s]. */
  int      tempo_push(tempo_t *t, float energy, int kick, double now_s, double *beat_t);
  float    tempo_bpm(const tempo_t *t);    /* 0 until the first estimate */
  ```

- [ ] **Step 1: Write the failing tests** in `tests/test_tempo.c`.
  - Reuse the v1 `CHECK` harness style.
  - Use a kick generator like `s_kick` in `tests/test_bounce.c`, parameterised by BPM: `0.8*sin(2π·60·τ)*exp(-30τ)` for τ = time since the last beat, during the first 80 ms.
  - Helper `drive(rate, ch, secs, sig, blk)` runs `beat_feed` in chunks of ≤ `d.window`, cutting the caller's blocks of size `blk` (0 = random 64..4096, seeded) the same way the glue does. For each completed window it calls `tempo_push`, and it records the emitted `beat_t`s and the `tempo_bpm` value after each push.
  ```c
  test_tempo_steady:          90, 120, 150 BPM kicks, 44100 and 48000 Hz, 12 s:
                              bpm 0 before 5 s; |bpm - true| <= 1.5 at 5.1 s and at 12 s
  test_tempo_syncopated:      4-beat bar, kicks at beats 0, 2, 2.5 + 0.3·sin(2π·80·τ)·exp(-12τ) bass pluck every beat,
                              plus 5 kHz hi-hat bursts every half beat, 120 BPM, 12 s -> |bpm - 120| <= 1.5
  test_tempo_change:          120 BPM for 20 s then 140 BPM for 20 s -> |bpm - 140| <= 1.5 at 40 s;
                              every nonzero bpm reported in [110, 150]
  test_tempo_phase:           120 BPM, 30 s: every beat_t after 10 s within 0.030 s of the nearest kick onset
  test_tempo_block_sizes:     steady 120 BPM at blk 1024, 1152, 576, 4096, 0 -> same bpm (±1.5) and phase (30 ms) results
  test_tempo_silence:         kicks 0-10 s, silence 10-13 s, kicks 13-25 s -> no beat_t in [11.0, 13.0];
                              a beat_t within 1.0 s after 13.0; bpm stays within 120 ±1.5 throughout after 5 s
  test_tempo_out_of_range_folds: 200 BPM kicks, 20 s -> bpm in 100 ±1.5 from first estimate on; 50 BPM -> 100 ±1.5
  test_tempo_no_bass_no_beats: 5 kHz hi-hat bursts at 120 BPM, 20 s -> bpm == 0 and no beat_t
  test_tempo_phase_shift_relocks: 120 BPM kicks with all onsets shifted +0.2 s from 15 s on, 30 s ->
                              every beat_t after 21 s within 0.030 s of the nearest (shifted) onset
  ```

- [ ] **Step 2: Run the tests.** `make test` fails to link (`tempo_new` undefined).

- [ ] **Step 3: Add the `bounce.h` and `bounce.c` outputs.** Add `BC_BEAT_FLOOR`, `windows`, `last_energy` and `last_kick` as specified above. Behaviour must not change otherwise, so the existing `test_bounce` stays green.

- [ ] **Step 4: Implement `src/tempo.c`** per spec §Tempo tracker.
  - **Envelope:** `max(0, log(e+1e-6) - log(e_prev+1e-6))`. A 10 s ring holds `10/window_s` values. Windows whose energy is below `BC_BEAT_FLOOR` push 0 and count toward silence.
  - **Estimate** at 5 s, then every 10 s of pushed audio time:
    1. Autocorrelate the mean-removed envelope for lags covering 60–180 BPM.
    2. Weight with `exp(-0.5·(log2(bpm/120)/1.0)²)`.
    3. Refine the argmax with a parabolic fit.
    4. Apply the steadiness rules from Global Constraints.
  - **Phase:** at each estimate, pick the grid offset (in envelope steps, refined parabolically) that maximises the summed envelope at grid positions. Between estimates, apply the kick-nudge rule.
  - **Silence:** more than 1 s since the last above-floor window means no emission, while the grid keeps advancing.
  - The builder may compensate the window latency (for example half a window) to meet the 30 ms phase target.

- [ ] **Step 5: Run the tests.** `make test` passes: all old tests and all `test_tempo` cases, with no warnings.

- [ ] **Step 6: Commit** `feat: tempo tracker with steady BPM and phase lock`.

---

### Task 2: Layout and choreography

**Files:**
- Create: `src/dance.h`, `src/dance.c`, `tests/test_dance.c`
- Modify: `Makefile` (add `build/test_dance`)

**Interfaces:**
- Produces, in `src/dance.h`:
  ```c
  #define BC_FRAME_W 640
  #define BC_FRAME_H 480
  #define BC_MARGIN    8
  typedef struct {
      float cone_h, cone_w;        /* resting visible size, px */
      float cx, cy;                /* C: base centre, px (y down) */
      float spread, rise, apex;    /* after fit guard */
      float squash_max;            /* after fit guard, <= 1.7, >= 1.0 */
  } dance_layout_t;
  dance_layout_t dance_layout(float aspect /* W/H */, int size_pct, float intensity, int dance);
  /* dance == 0: spread = rise = 0 (every hop in place at C) */

  typedef struct { float x, y, w, h, angle; } dance_pose_t; /* base centre px, drawn size px, radians: <0 leans left */
  typedef struct dance dance_t;     /* opaque */
  dance_t *dance_new(const dance_layout_t *l);
  void     dance_free(dance_t *d);
  void     dance_beat(dance_t *d, double t, double period); /* beat at audio time t; period = expected gap to next */
  dance_pose_t dance_pose(dance_t *d, double t);           /* advances internal state to t (t non-decreasing) */
  ```

- [ ] **Step 1: Write the failing tests** in `tests/test_dance.c`. "Default layout" means `dance_layout(0.85f, 100, 1.f, 1)` (dance on); "plain layout" means `dance_layout(0.85f, 100, 1.f, 0)`. "Beats" means `dance_beat(d, k*0.5, 0.5)` for k = 0, 1, 2, ….
  ```c
  test_layout_default:     cone_h within 62.4 ±0.5; cx == 320; |cy - (240 + cone_h/2)| < 0.5;
                           spread == 2*cone_w; rise == 0.5*cone_h; apex == 0.8*cone_h; squash_max == 1.7
  test_dance_off_in_place: plain layout: spread == 0, rise == 0; beats k=0..6: every landing pose at (cx, cy) ±0.5 px,
                           |angle| < 1e-3 at all samples, and mid-flight y < cy - 0.5*apex (it really hops)
  test_layout_fit_extremes: for dance {0,1} × aspect {0.8, 1.0} × size {50,100,200} × intensity {0.25,1,2}:
                           drive 14 beats at period 0.5, sample dance_pose every 1/240 s; every rotated pose rectangle
                           (corners from base centre, w, h, angle) lies within [8, 632] × [8, 472]; cone_h unchanged by guard
  test_dance_v_sequence:   default layout, beats k=0..6; pose at t = 0.5*(k+1) for k=0..5 has
                           (x - cx, cy - y) == (-spread, rise), (-spread, rise), (0,0), (+spread, rise), (+spread, rise), (0,0), ±0.5 px
  test_dance_lands_on_beat: same run; at every t = 0.5*(k+1): y equals the target spot's y ±0.5;
                           at t - 0.1: y is higher than the spot (y smaller) by > 1 px
  test_dance_tilt:         mid-flight of C→L (t = 0.075 + 0.2125): angle < -0.1 and >= -15°·π/180 - 1e-3;
                           mid-flight of the L in-place bounce (t = 0.5 + 0.2875): |angle| < 2°·π/180
  test_dance_squash:       some sample within 0.05 s after a landing has h < 0.95·cone_h (squash);
                           shortly after take-off h > 1.1·cone_h; at rest (2 s after last beat) |h - cone_h| < 0.02·cone_h
  test_dance_rest:         beats k=0..1 (cone ends at L), then none; at t = 0.5 + 0.5 + 0.5 + 1.0: pose at C, |angle| < 1e-3;
                           next beat at t0 = 3.0 then pose at 3.5 is at L (loop restarted)
  test_dance_continuous:   irregular beats at t = 0, 0.31, 0.45 (arrives mid-flight), 0.9, 1.6, 1.75, 2.4 with period = gap clamped to [0.25, 0.8];
                           sampling every 1/240 s, |Δx| and |Δy| between samples < 15 px; no NaN
  ```

- [ ] **Step 2: Run the tests.** `make test` fails to link.

- [ ] **Step 3: Implement `dance_layout`.**
  - `H = 0.13·480·size/100` and `W = H·aspect`. C base centre is at `(320, 240 + H/2)`.
  - Spread is `2·W·intensity`, rise is `0.5·H`, apex is `0.8·H·intensity`.
  - **Fit guard:** if the worst-case pose leaves the margin, scale spread down, then apex, then `squash_max` (not below 1.0), in that order, until it fits. A closed-form bound or a small bisection are both fine.
  - The worst case is the highest point (C or side spot, minus apex) with height `H·squash_max` and width `W/1.0` (unsquashed) rotated by 15°.

- [ ] **Step 4: Implement the choreography.**
  - **Hop timing:** a beat at `t` schedules take-off at `t + 0.15·period` and landing at `t + period`. The move is given by a loop index 0..5 per Global Constraints.
  - **Beat while airborne:** a beat that arrives while airborne (landing more than `0.1·period` away) is ignored. The current hop lands as planned.
  - **Flight path:** x is eased linearly from start to target spot. y is a parabola through both endpoints with its peak `apex` above the higher one.
  - **Tilt:** `angle = 15°·sign(Δx)·sin(π·progress)`, and 0 for in-place hops.
  - **Squash:** a damped spring (k ≈ 300, damping ≈ 12, as in v1's tuned values). It gets an impulse of `+2` at take-off and `-4` at landing, and is clamped to `[0.45, squash_max]`. Height is `H·squash` and width is `W/squash`.
  - **Rest:** with no beat for `period + 0.5 s`, finish the hop. If not at C, do a 0.4 s hop to C. Then rest and reset the loop index to 0.

- [ ] **Step 5: Run the tests.** `make test` passes with no warnings.

- [ ] **Step 6: Commit** `feat: V-dance choreography and fit-guarded layout`.

---

### Task 3: Drawing: rotated bilinear blit and image prep

**Files:**
- Modify: `src/draw.h`, `src/draw.c`, `tests/test_draw.c`

**Interfaces:**
- Produces, in `src/draw.h`:
  ```c
  /* Bilinear, alpha-blended, clipped. (bx,by) = base centre in frame px; the image's bottom-centre
     maps there, height dh upward, width dw; rotated by angle (radians, <0 leans left) about (bx,by). */
  void draw_blit_rotated(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                         const rgba_image_t *img, float bx, float by, float dw, float dh, float angle);
  int  image_crop_alpha(rgba_image_t *img);                 /* crop to alpha>=8 bbox; 0 ok, -1 ENOMEM/empty */
  int  image_downscale_box(rgba_image_t *img, unsigned h);  /* box filter (premultiplied) to height h, keep aspect; no-op if img->h <= h */
  ```
  This task only adds. `draw_shadow` / `draw_blit_scaled` stay until Task 4 removes their only caller and deletes them with their tests.

- [ ] **Step 1: Write the failing tests.** Use the v1 guard-pixel framebuffer, 64×48, pitch 72.
  ```c
  test_rot_upright:   2x2 opaque 0xFF00FF00, bx=32 by=40 dw=10 dh=20 angle=0 -> pixel(32,30)==0x00FF00; pixel(32,42)==bg; pixel(20,30)==bg
  test_rot_right_90:  same, angle=+π/2 -> pixel(45,40)==0x00FF00 (cone now extends to the right of base); pixel(32,25)==bg
  test_rot_half_alpha: 0x80FFFFFF over 0x000000, angle=0 -> channels of pixel(32,30) in 0x7C..0x84
  test_rot_clipped:   bx=-50 by=500 dw=400 dh=400 angle=0.7 -> no crash, guards intact
  test_crop_alpha:    10x10 transparent with opaque block cols 3..6 rows 2..8 -> w==4, h==7, all pixels opaque
  test_downscale_box: 256x256, left half 0xFFFF0000, right half 0x00000000 -> image_downscale_box(&img, 64) -> w==64 h==64;
                      pixel(10,32)==0xFFFF0000; every pixel with alpha>0 has red channel >= 0xF0 (no dark fringe)
  ```

- [ ] **Step 2: Run the tests.** `make test` fails to link.

- [ ] **Step 3: Implement the new functions in `src/draw.c`.**
  - **Rotated blit:** inverse-map each destination pixel in the rotated rect's clipped bounding box. Sample bilinearly in premultiplied space, then blend over the destination.

- [ ] **Step 4: Run the tests.** `make test` passes with no warnings.

- [ ] **Step 5: Commit** `feat: rotated bilinear blit, alpha crop and box downscale`.

---

### Task 4: VLC glue, options, cleanup, README

**Files:**
- Modify: `src/bouncycone.c`, `src/bounce.h`, `src/bounce.c` (delete `cone_phys_t`, `phys_*`, `BC_FLOOR_Y`/`BC_CONE_H`/`BC_TOP_MARGIN`/`BC_SQUASH_*`), `src/draw.h`, `src/draw.c` (delete `draw_shadow` and `draw_blit_scaled`), `tests/test_bounce.c` and `tests/test_draw.c` (delete the tests for removed functions), `Makefile`, `README.md`

**Interfaces:**
- Consumes: Task 1 `tempo_*` and the `beat_detector_t` outputs; Task 2 `dance_*`; Task 3 `draw_blit_rotated`, `image_crop_alpha` and `image_downscale_box`.

- [ ] **Step 1: Add the options to the module descriptor.**
  - `add_float_with_range("bouncycone-intensity", 1.0, 0.25, 2.0, N_("Bounce intensity"), N_("How high the cone hops and how wide it dances"), false)`
  - `add_integer_with_range("bouncycone-size", 100, 50, 200, N_("Cone size (%)"), N_("Cone size relative to VLC's own centred cone"), false)`
  - `add_bool("bouncycone-dance", false, N_("Dance left and right"), N_("Hop in a V between the centre and both sides instead of bouncing in place"), false)`
  - In Open, read them with `var_InheritFloat`, `var_InheritInteger` and `var_InheritBool`, then clamp; pass the bool to `dance_layout`.

- [ ] **Step 2: Update Open and Close.**
  - Load the icon (or the fallback cone at 256), `image_crop_alpha`, then `image_downscale_box(&img, 2·cone_h)` where `cone_h` comes from `dance_layout`. Pass the cropped icon's `w/h` to `dance_layout`.
  - Create `tempo_new(beat.window / (float)rate)` and `dance_new(&layout)`. Free both in Close and on every Open error path.

- [ ] **Step 3: Update the Thread loop.** Keep the chunking.
  1. After `beat_feed`, if `beat.windows` changed, call `tempo_push(t, beat.last_energy, beat.last_kick, now, &bt)`. `now` is `audio_pos/rate` after the chunk.
  2. If `tempo_bpm(t) > 0` and it returned a beat, call `dance_beat(d, bt, 60/bpm)`.
  3. Otherwise, while `tempo_bpm(t) == 0`, a detector beat calls `dance_beat(d, now, clamp(now - last_detector_beat, 0.25, 0.8))`.
  4. **Render:** `draw_clear(0x000000)`, take `p = dance_pose(d, frame_time)`, then `draw_blit_rotated(fb, 640, 480, pitch, &img, p.x, p.y, p.w, p.h, p.angle)`.
  5. Log each new tempo with `msg_Dbg(p_filter, "tempo %.1f BPM", bpm)` when it changes by ≥ 0.5.

- [ ] **Step 4: Delete the dead v1 code and its tests** (listed under Files), then run `make -B && make test`. Expected: no warnings, all tests pass, and `nm -D --defined-only build/libbouncycone_plugin.so` shows only `vlc_entry*`.

- [ ] **Step 5: Headless checks** (the user's `vlcrc` has `repeat=1`, so always pass `--ignore-config`).
  1. Make a 30 s 120 BPM test MP3 with kicks, an 80 Hz bass pluck on every beat and hi-hats:
     `ffmpeg -f lavfi -i "aevalsrc='0.8*sin(2*PI*60*t)*exp(-30*mod(t,0.5))+0.3*sin(2*PI*80*t)*exp(-12*mod(t,0.5))+0.1*sin(2*PI*5000*t)*exp(-60*mod(t,0.25))':s=44100:d=30" build/v2.mp3`
  2. Run it with frames and debug log:
     `VLC_PLUGIN_PATH=$PWD/build cvlc --ignore-config -vv --audio-visual=bouncycone --video-filter=scene --scene-format=png --scene-ratio=1 --scene-path=build/v2frames --scene-prefix=f --vout=dummy --aout=dummy --play-and-exit build/v2.mp3 2>&1 | grep -i "bouncycone\|tempo"`
  3. Expected: exit 0, and a `tempo 120.x BPM` line (±1.5) appears after about 5 s with no later line outside 118.5–121.5.
  4. Default settings first: frames around 10 s show the small cone hopping in place at the centre, upright. Then rerun with `--bouncycone-dance`: frames around 10 s show the cone visiting C, L and R; the side spots are higher than C; it tilts while travelling; the background is black.
  5. Save 4 samples as `build/v2-sample-{rest,left,travel,right}.png`.
  6. Repeat with `--bouncycone-dance --bouncycone-size=200 --bouncycone-intensity=2`. In every frame, the 8 px border rows and columns are pure black.
  7. Run `VLC_PLUGIN_PATH=$PWD/build vlc --ignore-config -H --advanced 2>/dev/null | grep bouncycone-`. Expected: both options are listed.

- [ ] **Step 6: Update `README.md`.**
  - Describe the default (tempo-locked bounce in place) and the optional dance (V pattern, `--bouncycone-dance`).
  - Document the settings and where they live (Preferences → All → Audio → Visualizations → Bouncy Cone), with the command-line forms `--bouncycone-intensity=1.5 --bouncycone-size=150`, and note that changes apply from the next track.

- [ ] **Step 7: Commit** `feat: tempo-locked V-dance in VLC with intensity and size options`.
