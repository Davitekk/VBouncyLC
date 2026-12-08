# Bouncy Cone v2: steady tempo, V-dance, settings (design)

Builds on `2026-12-08-bouncy-cone-design.md` (v1). Everything there still holds unless this
document changes it.

## Intent
The user tried v1 with real music. They want the cone to follow the song's **steady tempo**
rather than react to every bass hit, to be **small and centred like VLC's own idle cone**, to
dance in a **V pattern** between the centre and the two sides, and to have a setting for
**bounce intensity**. It is still a silly, very bouncy toy.

## Goals
1. **Tempo-locked hops.** Measure the song's BPM, hop exactly on that steady beat, and
   re-check the tempo every 2 s of audio (first built at 10 s; the user asked for faster) so it adapts without jitter.
2. **Size and place by default.** At default settings the resting cone matches VLC's idle cone
   in the user's screenshot: centred in the picture, about **13 % of the picture height**, on
   a **black** background.
3. **V-dance**, one move per beat, in a 4-beat loop (decided, see below), as an **opt-in setting**.
   **By default the cone just bounces in place at the centre** on every beat (decided by the user).
4. **Settings** in Preferences → All → Audio → Visualizations → Bouncy Cone:
   **Bounce intensity** and **Cone size**.

## Non-goals
Same as v1 (no Audio-menu entry, no Windows yet, no VLC 4, no 3D). Also none of these:
changing the settings live while a visualization is playing (they apply the next time it
starts), user-chosen colours or background, and a manual BPM override.

## Anti-goals
- Hops drifting off the beat, or the tempo flickering between values (for example
  doubling and halving).
- The cone leaving the picture at any setting.
- Jagged, pixelated cone edges at the new small size.
- Anything that stalls VLC's audio thread (the v1 rule still applies).

## Approaches (tempo measurement)
- **A. Bass-onset autocorrelation with phase locking: picked.** Build an onset envelope from
  the bass energy, autocorrelate the last ~10 s, pick the best tempo in 60–180 BPM, and align
  the beat grid to the actual kicks. It is robust to syncopation, at about 150 lines of C.
- B. Histogram of inter-kick gaps from the v1 detector. It is smaller, but it confuses
  half-time and syncopated drums and drifts to double or half speed.
- Ruled out: a beat-tracking library (aubio), because it adds a dependency that complicates
  the planned Windows build.

## Decided with the user
- **Tempo** comes from approach A. The first estimate is made after **5 s** of audio, then it
  is re-estimated **every 2 s** (was 10 s; the full phase refit stays at 10 s, see Estimate). Until the first estimate exists, the v1 beat detector drives
  the hops.
- **V-dance loop**, one move per beat. Spots: **C** is the centre and resting place. **L** and
  **R** are side spots placed a little higher than C, so the path makes a V.
  | Beat | Move |
  |---|---|
  | 1 | hop C → L, tilted toward the left |
  | 2 | hop L → C |
  | 3 | hop C → R, tilted toward the right |
  | 4 | hop R → C, then repeat |

  (First built as a 6-beat loop with an in-place bounce at L and at R; after trying it the
  user asked for the cone to go straight back to the centre instead.)
- **Intensity** scales how high the hops arc and how wide the V is.
- Stretch on take-off, squash on landing, and a tilt toward the travel direction (option "C,
  both" from the conversation).

## Design

### Tempo tracker (new, pure C, no VLC dependency, unit-tested)
- **Onset envelope:** one value per analysis window (the v1 ~23 ms windows, ≈43 values/s).
  Each value is the positive part of the window-to-window increase in log bass energy
  (half-wave-rectified flux); rises below 0.15 are ignored as wobble and rises above 2.5
  are capped. Keep the last 10 s in a ring buffer.
- **Estimate** (at 5 s, then every 2 s of audio; the full-buffer phase refit runs only every 10 s, or 10 s after a kick relock, because the 10 s buffer must mostly hold the current phase to judge it; a tempo is dropped after 5 weak estimates in a row, ~10 s):
  1. Autocorrelate the envelope over the lags that correspond to 60–180 BPM.
  2. Multiply by a gentle preference curve centred near 120 BPM, a log-Gaussian, so that
     double and half tempos lose ties.
  3. Refine the peak with parabolic interpolation, so the BPM is not limited to whole lags.
  4. Confidence: the peak score over the envelope power. Noise, speech and random notes
     score below ~0.55, beats 0.6–2. Taking a tempo needs 0.6 (retried every 1 s until
     then) and a second estimate 1 s later of at least 0.6, otherwise it is dropped. Keeping
     it needs 0.4; two estimates in a row below that drop it (no tempo, no beats), and a
     confident estimate replaces a tempo whose last estimate fell below 0.4 straight away.
- **Steadiness:**
  - A new estimate within ±4 % of the current one is blended in (70 % old, 30 % new).
  - A bigger change is accepted only if two consecutive estimates agree within ±4 %. Only then
    does the tempo jump, which handles real tempo changes.
  - A result that is exactly double or half of the current tempo (±4 %) is ignored.
- **Phase:**
  - At each estimate, choose the grid offset that maximises the summed envelope at grid
    positions over the buffer.
  - Between estimates, when a v1-detected kick falls within ±15 % of a period from a predicted
    beat, nudge the phase 20 % of the way toward the kick, and lengthen the period by 0.025
    times the miss (within ±4 % of the last estimate), so a drifting live tempo is followed.
    A kick on the half beat nudges toward the half beat.
  - A refit keeps the phase within ±1/8 period of the current one unless another phase fits
    1.3× better on two refits in a row that agree. Four kicks in a row off the grid (not
    counting kicks near ¼, ½, ¾ of a period) trigger a refit on the last few periods.
- **Silence:** if the bass energy stays below the v1 floor for more than 1 s, emit no beats
  and make no estimates; after 2 s of silence, estimates use only the envelope since the sound
  came back (a run of zeros would fake periodicity).
  The cone returns to C and rests. The tempo is kept, so it resumes cleanly.
- **Output:** "a beat happens at audio time t" events, plus the current period. All of this is
  block-size independent, like v1.

### Choreography (replaces v1's free gravity physics)
- **Default (dance off):** every beat is an in-place hop at C: same timing, arc (apex
  `0.8·H·intensity`), squash and stretch, no tilt. Intensity scales the apex only.
- **Dance on:** the 4-beat V loop below.
- **Timing:** each move is a keyframed hop that takes off on a beat and lands exactly on the
  next beat. The flight time is one period minus a short ground contact (~15 % of the period,
  where the landing squash happens). That is what makes the dance look locked to the music.
- **Path:** horizontal position is interpolated from the start spot to the target spot. The
  vertical position is a parabola whose apex is `apex_height` above the higher of the two
  spots. An in-place bounce at L or R uses the same arc with no horizontal travel.
- **Body:**
  - Squash and stretch use v1's damped spring: a stretch impulse at take-off and a squash
    impulse at landing.
  - Tilt follows the horizontal travel direction, up to about ±15°. It eases back to 0 during
    the in-place bounce and while resting.
- **Driver:** before the tempo is known, v1 detector beats drive the same loop, one move per
  detected beat, with the flight time set from the time since the previous beat, clamped to
  0.25–0.8 s. This warm-up lasts at most 10 s of audio after the sound starts (or starts
  again after 2 s of silence); sound that yields no confident tempo by then (speech, noise)
  leaves the cone at rest until a tempo is found, and so does a dropped tempo.
- **Rest:** with no beats for more than one period plus 0.5 s, the cone finishes its move, goes
  back to C and rests upright.

### Layout (in the 1440×1080 frame, which VLC scales to the window)
First built at 640×480; VLC scaled that *up* to the window and the cone looked blurry, so
the frame is now large enough that VLC scales it down instead. The 256 px icon is drawn at
about 140 px by default.
Let `H` be the cone height and `W` the cone width, from the icon's aspect ratio.

| Thing | Value |
|---|---|
| Cone height at default size | `H = 0.13 × 1080 ≈ 140 px` |
| Resting spot C | cone centred in the frame |
| Side spots L and R | `±2·W·intensity` horizontally, `0.5·H` higher than C |
| Hop apex | `0.8·H·intensity` above the higher endpoint |

- **Fit guard:** at every setting combination, the whole cone (including max stretch, tilt and
  apex) must stay inside the frame with an 8 px margin. If a combination would not fit,
  shrink the V spread and apex, never the cone. This is a pure function, tested at the
  extreme settings.
- **Background:** black (`0x000000`). The v1 floor shadow is dropped: with the V's spots at
  different heights there is no floor, and VLC's idle cone has none.

### Drawing
- New: alpha-blended blit with **rotation** (for tilt) and **bilinear sampling**.
- The icon is box-filtered down once at start, to about 2× the default drawn height, so the
  small cone stays smooth. The fallback cone gets the same treatment.

### Settings (VLC module options, read once when the visualization starts)
| Option | Label | Range | Default |
|---|---|---|---|
| `bouncycone-intensity` | Bounce intensity | 0.25–10 (was 2.0; raised at the user's request, the fit guard caps the hop at the frame top) | 1.0 |
| `bouncycone-size` | Cone size (%) | 50–200 | 100 |
| `bouncycone-jelly` | Jelly Physics Amplifier | 0–4 (v1.2: scales the squash impulses, divides the damping, widens the squash limits) | 1.0 |
| `bouncycone-dance` | V Bounce (was "Dance left and right" before v1.2) | on/off | **off** |
| `bouncycone-mix` | Mix bounce and V Bounce (v1.2: each 4-beat loop is a V or in place at random; implies the V layout) | on/off | off |
| `bouncycone-rgb` | RGB cone (v1.2: hue-rotation colour matrix applied in the blit) | on/off | off |
| `bouncycone-rgb-speed` | RGB speed (turns per 4 s) | 0.1–10 | 1.0 |
| `bouncycone-fps` | Frame rate | 24–120 | 60 |
| `bouncycone-blur` | Motion blur | on/off | off |
| `bouncycone-blur-strength` | Motion blur strength | 0.25–4 | 1.0 |
| `bouncycone-tempo-every` | Tempo check interval (s) | 0.1–60 | 2 |
| `bouncycone-tempo-song` | Use the song's main tempo | on/off | off |

- **Tempo check interval** (v1.1, asked for by the user): the 2 s estimate interval is a
  setting. A tempo is dropped after weak estimates in a row for about 10 s (at least 2), so
  that rule does not change with the interval. The full phase refit stays every 10 s. Each
  estimate still reads the last 10 s of onsets, so even at 0.1 s a tempo change shows after
  ~4–5 s (tested: 120 → 140 BPM taken 4.6 s after the change). CPU cost at 0.1 s is
  negligible.
- **Song's main tempo** (v1.1, asked for by the user as "the most used BPM of the whole
  song"): a visualization only hears the song as it plays, so the whole song cannot be
  analysed up front. Instead every confident estimate is tallied in 0.25 BPM steps
  (60–180), and the tempo used is the busiest step with its two neighbours (their mean
  estimate). It replaces the latest estimate in the usual rules (blend is skipped, a switch
  still needs two estimates). The tally lives as long as the track (seeks keep it). Tested:
  a 15 s bridge at 100 BPM in a 120 BPM song leaves it at 120; a lasting 120 → 140 change
  is taken once 140 has played longer than 120.

- **Frame rate** (added after v2, asked for by the user for a 180 Hz monitor): frames were
  fixed at 30 fps. VLC 3 gives a visualization no way to read the monitor's refresh rate,
  so it is a setting. Cost grows with it: in a headless test at 180 fps, drawing took
  ~1.3 ms a frame and VLC's own video thread ~3.8 ms a frame moving the 1440×1080 picture.
  On the user's 180 Hz screen, 180 fps looked like ~40: VLC 3's video thread shows a picture
  only once the previous one is drawn (texture upload + waiting for vsync) plus 4 ms of slack
  (`VOUT_MWAIT_TOLERANCE`), and skips to the next one silently when it is already due. The
  range is capped at 120; the user found 60 fps with motion blur much smoother.
- **Motion blur** (same request): each frame averages the cone over the last
  `strength / 120` s (strength 1 = half a frame at 60 fps), with one copy per ~2 px of
  motion, at most 12, so a still cone costs nothing extra. The dance only moves forward in
  time, so the plugin keeps a pose every ms over the blur length and reads the past from it.

- They appear under Preferences → All → Audio → Visualizations → Bouncy Cone.
- They can also be set on the command line, for example `--bouncycone-intensity=1.5`.
- The README documents both.

### Tests (assert-based, like v1)
- **Tempo, steady:** synthetic kicks at 90, 120 and 150 BPM. The estimate after 5 s is within
  ±1.5 BPM.
- **Tempo, syncopated:** a pattern with kicks on 1 and the "and" of 2, plus hi-hats on
  eighths, at 120 BPM. The estimate is 120 ± 1.5, not 60 or 240.
- **Tempo change:** 120 → 140 BPM at 20 s. The tracker reports 140 ± 1.5 within two re-estimates
  and never reports 70 or 280.
- **Phase:** predicted beats land within 30 ms of the true kicks once locked.
- **Block sizes:** all of the above also hold at block sizes 1152, 576, 4096 and random.
- **Silence:** no beats during silence, and beats resume after it.
- **Choreography:** over 6 beats the landing spots run C→L, L, L→C, C→R, R, R→C, and landings
  fall exactly on beat times. Tilt is 0 during in-place bounces.
- **Fit:** the cone's bounding box (rotated, stretched, at the apex) stays inside the margin
  at size 50 % and 200 % combined with intensity 0.25 and 2.0.
- **Drawing:** the rotated blit at 0° matches the unrotated blit, at 90° the bounding box
  swaps, and clipping stays safe.

## Builder questions settled (my calls)
- **Loop counter, not bars.** Beat 1 of the 4-beat loop is simply the first beat after the
  visualization starts or after a rest; there is no downbeat/bar detection.
- **Warm-up → tempo handover.** The loop index carries over and the cone is not reset. A hop
  already in flight lands at its planned time; the next take-off waits for the next grid
  beat (the ground contact absorbs the difference). From then on every take-off is a grid beat.
- **Rest/resume.** After the tempo is known, "no beats" only happens via the silence rule.
  A hop in flight always completes at its planned time; then the cone hops back to C if not
  already there and rests upright. When beats resume, the loop restarts at beat 1 from C.
- **Size and fit.** Cone size range is **50–200 %** (300 % cannot fit a full stretch in the
  frame). The fit guard clamps to the 8 px margin by shrinking V spread and apex, down to zero;
  if the stretched cone still would not fit, it lowers the maximum stretch for that size. It
  never shrinks the resting cone.
- **What H measures.** `H` and `W` are the visible cone's bounding box: transparent padding is
  cropped from the icon (and fallback) at load. Squash/stretch scale about the base centre
  (as in v1); tilt pivots at the base centre.
- **Envelope rate.** The onset envelope uses the v1 analysis window, which is already a fixed
  duration (`rate·1024/44100` frames ≈ 23 ms) at any sample rate. Tempo accuracy target is
  ±1.5 BPM (parabolic peak interpolation); the builder may lengthen the analysis buffer if
  needed to meet it, but not shorten the 5 s first estimate.
- **"Exactly on the beat"** is tested on the dance model's continuous time (a pure function of
  audio time), not on rendered frames; frame dating stays as in v1.
- **Options** use `add_float_with_range` / `add_integer_with_range` and are also clamped in
  code when read.
- **Test signals** reuse v1's synthetic kick generator; tempo tests run at 44.1 and 48 kHz.

## My calls (correct any)
- 13 % height, the V geometry (2 cone-widths out, half a cone-height up), the apex 0.8·H,
  the ±15° tilt and the ±4 % steadiness window are starting values, tuned by eye.
- Settings apply the next time the visualization starts (per track), not live.
- The floor shadow is removed, and the background is black.
- The v1 detector stays and is reused for warm-up and phase nudging.

## Left to the builder
Exact envelope and autocorrelation details within the description above, spring constants,
easing curves, and the file split (a new `tempo.c` and `dance.c` next to `bounce.c` is
expected).

## Seeking
- VLC flushes the filter on a seek. The worker then calls `tempo_seek`: the tempo is kept,
  the onset history and the beat phase are dropped, and the phase is refitted on the first
  2.5 s of audio after the seek (the old grid keeps the cone hopping meanwhile). Without
  this, a seek that landed near a quarter, half or three-quarter beat could take ~20 s to
  find the beat again, because kicks there are treated as syncopation.
- A phase fit with no grid to stay near (song start, after a seek) can tie between the beat
  and the half beat when the music has offbeat bass. When the half-beat grid fits the onsets
  within 80 %, the grid that lands on more bass energy (the kicks) wins.

## v1.2 notes

- **Tempo kept through quiet parts.** A confirmed tempo is no longer dropped after a run of
  weak estimates (breakdowns, quiet outros); only an unconfirmed first estimate is. Before,
  some songs stopped the cone for good mid-track.
- **Jelly** scales the spring's impulses by `j`, divides its damping by `max(j, 1)`, and for
  `j > 1` widens the squash limits (min `max(0.25, 0.45 − 0.07(j−1))`, max
  `min(2.5, 1.7 + 0.3(j−1))`); the fit guard uses those limits, so the cone still stays in frame.
- **Mix** draws one random bit per 4-beat loop (xorshift, seeded from the clock).
- **RGB** rotates the hue with the CSS `hue-rotate` matrix (Rec. 709 luminance kept), applied to
  the premultiplied colour and clamped so it stays valid.
