# Bouncy Cone Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A VLC 3.x visualization plugin, `bouncycone`, that shows VLC's real cone icon jumping, squashing and stretching on the beats of the music. Linux first.

**Architecture:** Two pure-C units with no VLC dependency (beat detection + bounce physics, and software drawing) that are unit-tested with plain `assert` programs. A thin VLC module glues them in: it copies the audio blocks into a FIFO, and a worker thread analyses them and pushes RGB32 frames to the vout it gets from `aout_filter_RequestVout` (the same pattern as VLC's own `visual` module).

**Tech Stack:** C11 (gnu11), VLC 3.0 plugin headers via `pkg-config vlc-plugin`, GNU make, GitHub Actions (Ubuntu).

**Spec:** `docs/superpowers/specs/2026-12-08-bouncy-cone-design.md`

## Global Constraints

- VLC 3.x only. The plugin file is `libbouncycone_plugin.so`, with module shortcut `bouncycone` and shortname "Bouncy Cone".
- No new dependencies beyond the VLC plugin headers and libc/libm.
- No VideoLAN artwork in the repo or release. The cone image is loaded at runtime from `file:///usr/share/icons/hicolor/256x256/apps/vlc.png`, with a code-drawn fallback cone.
- Frames are RGB32 at a fixed 640×480. Pixels are `uint32_t` `0x00RRGGBB` (masks R=0xff0000, G=0x00ff00, B=0x0000ff).
- Licence: LGPL-2.1-or-later.
- Never stall VLC's audio thread: the audio callback only copies the block into a FIFO and returns the input untouched.
- Nothing is pushed to GitHub by the plan. Publishing the public repo is a separate step the user approves.

## Review Focus

1. Mono, 5.1, 48 kHz and 96 kHz input should detect the same beats as 44.1 kHz stereo. Test: `test_beat_rates_and_channels`.
2. Pause, seek and track change cause a large time gap, and the cone must not teleport or explode. Test: `test_phys_huge_dt`.
3. Loud, compressed music (kicks over a constant bass drone) must still bounce. Test: `test_beat_over_drone`.
4. Silence followed by loud music must produce no NaN or inf and still detect the kicks. Test: `test_beat_after_silence`.
5. If the icon file is missing, the fallback cone must be visible. Test: `test_fallback_cone`, plus manual step Task 3 Step 6.

---

## File Structure

```
Makefile                 build, test, install, uninstall
src/bounce.h / bounce.c  beat detector + cone physics (no VLC)
src/draw.h / draw.c      framebuffer drawing + fallback cone (no VLC)
src/bouncycone.c         VLC module: descriptor, Open/Close, FIFO, worker thread
tests/test_bounce.c      assert-based checks for bounce.c
tests/test_draw.c        assert-based checks for draw.c
README.md, LICENSE, .github/workflows/build.yml
```

---

### Task 1: Repo, beat detector and physics

**Files:**
- Create: `Makefile`, `src/bounce.h`, `src/bounce.c`, `tests/test_bounce.c`, `.gitignore` (`build/`)

**Interfaces:**
- Produces (`src/bounce.h`):
  ```c
  typedef struct { float lp; float avg; float cooldown_s; unsigned rate; } beat_detector_t;
  void  beat_init(beat_detector_t *d, unsigned rate);
  /* Interleaved float32 samples. Returns 0 if no beat, else strength in (0, 2]. */
  float beat_feed(beat_detector_t *d, const float *samples, unsigned frames, unsigned channels);

  typedef struct { float y, vy, squash, vsquash; } cone_phys_t; /* y px above floor (>=0); squash 1 = rest, >1 tall/thin, <1 short/wide */
  void phys_init(cone_phys_t *p);
  void phys_kick(cone_phys_t *p, float strength);
  void phys_step(cone_phys_t *p, float dt);
  ```

- [ ] **Step 1: Set up the repo.** Run `git init -b main`, add the `.gitignore`, and commit the spec (`docs/superpowers/specs/…`) and this plan as `docs: design and plan`.

- [ ] **Step 2: Write the failing tests** in `tests/test_bounce.c`. Helper `gen(rate, ch, secs, fn)` returns interleaved samples. Helper `count_beats(buf, frames, ch, rate, block=1024)` feeds the samples block by block. "Kick" means `0.8*sin(2π·60·t)*exp(-30·τ)` for τ = time since the last 0.5 s tick, during the first 80 ms of each tick and 0 after that.
  ```c
  test_beat_silence:            4 s of zeros, 44100 stereo -> 0 beats
  test_beat_kicks:              4 s kicks @120 BPM, 44100 stereo -> 7..9 beats
  test_beat_hihat_ignored:      4 s 5 kHz bursts, same envelope -> 0 beats
  test_beat_rates_and_channels: kicks, (48000,1) (96000,2) (44100,6) -> each 7..9
  test_beat_over_drone:         kicks + constant 0.3*sin(2π·100·t) -> >= 6 beats
  test_beat_after_silence:      2 s zeros then 4 s kicks -> 7..9 beats; d.avg and d.lp isfinite
  test_beat_zero_frames:        beat_feed(&d, NULL, 0, 2) == 0
  test_phys_rest:               phys_init, 200 steps of 1/60 -> y==0, |squash-1|<0.02
  test_phys_jump_and_land:      kick(1); max y > 50; y >= 0 every step; after 2 s y==0 and |squash-1|<0.02
  test_phys_stronger_higher:    peak y after kick(2) > peak y after kick(0.3)
  test_phys_huge_dt:            kick(2); phys_step(&p, 5.0) -> isfinite(y), 0 <= y <= 1000, isfinite(squash)
  ```

- [ ] **Step 3: Add the Makefile** with `CFLAGS=-std=gnu11 -O2 -Wall -Wextra -fPIC`. Target `test` builds `build/test_bounce` from `tests/test_bounce.c src/bounce.c -lm` and runs it (later tasks add `test_draw`). Run `make test`. Expected: the link fails (`beat_init` undefined).

- [ ] **Step 4: Implement `src/bounce.c`.** Starting values (tune by eye later; keep the tests green):
  - Bass: one-pole low-pass at about 150 Hz on the channel-averaged sample (`a = 1 - exp(-2π·150/rate)`). Block energy is the mean of `lp²`.
  - `avg`: an exponential moving average of block energy with a time constant of about 1 s, computed from `frames/rate`. It never divides by zero (add `1e-9`).
  - Beat: `energy > 1.4·avg + 1e-6` and `cooldown_s <= 0`. Strength is `min(2, energy/avg - 1)`. Cooldown is 0.15 s, reduced by `frames/rate` each call.
  - Physics: gravity 2500 px/s². A kick sets `vy = 500 + 700·strength` and nudges `vsquash += 2·strength` (stretch). Landing (y hits 0 while vy<0) sets `y=0, vy=0, vsquash -= 4` (squash). Squash is a damped spring toward 1 (k about 300, damping about 12). Clamp `dt` to 0.1 s, `y` to [0, 1000] and `squash` to [0.5, 1.6].

- [ ] **Step 5: Run `make test`.** Expected: every test prints `ok`, exit code 0.

- [ ] **Step 6: Commit** `feat: beat detector and bouncy physics`.

---

### Task 2: Drawing

**Files:**
- Create: `src/draw.h`, `src/draw.c`, `tests/test_draw.c`
- Modify: `Makefile` (add `test_draw` to `test`)

**Interfaces:**
- Produces (`src/draw.h`), where `pitch` is the row stride in pixels:
  ```c
  typedef struct { unsigned w, h; uint32_t *px; } rgba_image_t;   /* 0xAARRGGBB, straight alpha */
  void draw_clear(uint32_t *fb, unsigned w, unsigned h, unsigned pitch, uint32_t rgb);
  void draw_shadow(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                   int cx, int cy, int rx, int ry, float opacity);           /* darkens, soft edge */
  void draw_blit_scaled(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                        const rgba_image_t *img, int cx, int bottom_y, int dw, int dh); /* nearest, alpha blend, clipped */
  int  draw_fallback_cone(rgba_image_t *out, unsigned size);   /* mallocs out->px; 0 ok, -1 ENOMEM */
  ```

- [ ] **Step 1: Write the failing tests** in `tests/test_draw.c`. Use a 64×48 framebuffer with `pitch=72`. The 8 guard pixels at the end of each row are filled with `0xDEADBEEF` and must stay unchanged in every test.
  ```c
  test_clear:            draw_clear(...,0x101820) -> all w*h pixels == 0x101820, guards intact
  test_blit_opaque:      2x2 image all 0xFF00FF00, blit cx=32 bottom=40 dw=10 dh=20 ->
                         pixel(32,30)==0x00FF00; pixel(32,41)==bg; pixel(20,30)==bg
  test_blit_transparent: image all 0x00FF0000 -> framebuffer unchanged
  test_blit_half_alpha:  0x80FFFFFF over 0x000000 -> each channel of pixel(32,30) in 0x7C..0x84
  test_blit_clipped:     blit cx=-5 bottom=200 dw=100 dh=400 -> no crash, guards intact
  test_shadow:           draw_shadow on 0x808080, cx=32 cy=40 rx=20 ry=4 op=0.5 ->
                         pixel(32,40) darker than 0x808080; pixel(0,0)==0x808080
  test_fallback_cone:    draw_fallback_cone(&img,128)==0; corner (0,0) alpha==0;
                         some pixel with R>200,G 80..180,B<80 (orange); some pixel with R,G,B>220 (white stripe)
  ```

- [ ] **Step 2: Run `make test`.** Expected: `test_draw` fails to link.

- [ ] **Step 3: Implement `src/draw.c`.**
  - Blit maps each destination pixel to a source pixel by nearest neighbour. The destination rect is `[cx-dw/2, cx+dw/2) × [bottom_y-dh, bottom_y)`, clipped to the frame. Blend is `dst = src·a + dst·(1-a)` per channel.
  - Shadow: an ellipse whose darkening goes from `opacity` at the centre down to 0 at the rim.
  - Fallback cone: a trapezoid narrowing upward, orange `0xFF8800`, with two white horizontal bands at about 35% and 60% of its height, a dark-orange square base at the bottom 12%, and transparent everywhere else.

- [ ] **Step 4: Run `make test`.** Expected: all `ok`, exit 0.

- [ ] **Step 5: Commit** `feat: software drawing and fallback cone`.

---

### Task 3: VLC module

**Files:**
- Create: `src/bouncycone.c`
- Modify: `Makefile` (target `all` → `build/libbouncycone_plugin.so`)

**Interfaces:**
- Consumes: everything in `bounce.h` and `draw.h`.
- Produces: `build/libbouncycone_plugin.so`, loadable by VLC 3 as module `bouncycone`.

- [ ] **Step 1: Add the Makefile target `all`.** Compile `src/*.c` with `$(shell pkg-config --cflags vlc-plugin) -DMODULE_STRING=\"bouncycone\"` and link with `-shared $(shell pkg-config --libs vlc-plugin) -lm`.

- [ ] **Step 2: Write `src/bouncycone.c`.**
  - Module descriptor: `set_shortname(N_("Bouncy Cone"))`, `set_description(N_("Bouncy Cone visualization"))`, `set_category(CAT_AUDIO)`, `set_subcategory(SUBCAT_AUDIO_VISUAL)`, `set_capability("visualization", 0)`, `set_callbacks(Open, Close)`, `add_shortcut("bouncycone")`. Include `<vlc_common.h>` first, then `<vlc_plugin.h>`, `<vlc_filter.h>`, `<vlc_aout.h>`, `<vlc_vout.h>`, `<vlc_block.h>`, `<vlc_image.h>`, `<vlc_url.h>`.
  - **Open:**
    1. Force float32: `fmt_in.audio.i_format = VLC_CODEC_FL32` and `fmt_out.audio = fmt_in.audio`.
    2. Build a `video_format_t`: RGB32, 640×480 visible and full, SAR 1:1, and the masks from Global Constraints.
    3. Call `aout_filter_RequestVout(p_filter, NULL, &fmt)` and fail with `VLC_EGENERIC` if it returns NULL.
    4. Load the icon with `image_HandlerCreate` plus `image_ReadUrl` (output chroma `VLC_CODEC_RGBA`), convert it to `rgba_image_t` 0xAARRGGBB, then free the picture and the handler. On failure call `draw_fallback_cone(&img, 256)`.
    5. Initialise `beat_init` with `fmt_in.audio.i_rate`, `phys_init`, a `block_FifoNew()` and a `vlc_clone` worker.
    6. Set `pf_audio_filter = DoWork`.
  - **DoWork:** `block_FifoPut(fifo, block_Duplicate(in))` if the duplicate is non-NULL, then return `in`. Do nothing else.
  - **Worker loop:**
    1. `block_FifoGet`.
    2. `beat_feed`, then `phys_kick` if strength > 0, then `phys_step(dt = frames/rate)`.
    3. Render a frame once at least 1/30 s of audio has gone by since the last frame: get `vout_GetPicture`, `draw_clear(0x101820)`, then draw the shadow under the cone. The shadow width scales with `1 - y/400` (min 0.3).
    4. Blit the cone at `cx=320`, `bottom_y = 430 - y`, `dh = 260·squash`, `dw = 260·aspect/squash`, where aspect is `img.w/img.h`.
    5. Set `pic->date = block->i_pts`, then `vout_PutPicture`, then release the block.
    6. Get `fb` and `pitch` from `pic->p[0].p_pixels` and `pic->p[0].i_pitch / 4`.
  - **Close:**
    1. `vlc_cancel` + `vlc_join` the worker, with `block_FifoGet` as the cancellation point.
    2. `block_FifoRelease`.
    3. `aout_filter_RequestVout(p_filter, p_sys->p_vout, NULL)`.
    4. Free the image and `p_sys`.

- [ ] **Step 3: Build.** Run `make`. Expected: `build/libbouncycone_plugin.so` is created with no warnings.

- [ ] **Step 4: VLC sees the module.** Run `VLC_PLUGIN_PATH=$PWD/build vlc --reset-plugins-cache --list 2>/dev/null | grep -i bouncy`. Expected: one line containing `bouncycone` and `Bouncy Cone visualization`.

- [ ] **Step 5: It bounces.** Make a 10 s 120 BPM kick track:
  `ffmpeg -f lavfi -i "aevalsrc='0.8*sin(2*PI*60*t)*exp(-30*mod(t,0.5))':s=44100:d=10" build/kick.wav`
  Then run `VLC_PLUGIN_PATH=$PWD/build vlc --audio-visual=bouncycone --play-and-exit build/kick.wav`.
  Expected: a window shows the real VLC cone hopping twice per second, stretching in the air and squashing on landing, with no error lines about `bouncycone` on the console. Ask the user to watch it with real music too.

- [ ] **Step 6: Fallback check.** Temporarily build with the icon URL changed to a non-existent path (`make CFLAGS+=-DBC_ICON_URL=\"file:///nope.png\"`; the source uses `#ifndef BC_ICON_URL` to set the default). Rerun Step 5. Expected: the drawn orange cone bounces instead. Rebuild normally afterwards.

- [ ] **Step 7: Stop and seek.** During Step 5 with a real song, pause, seek and skip to the next track. Expected: no crash or hang, and the cone resumes without teleporting.

- [ ] **Step 8: Commit** `feat: VLC bouncycone visualization module`.

---

### Task 4: Install, README, licence, CI

**Files:**
- Create: `README.md`, `LICENSE` (LGPL-2.1 text), `.github/workflows/build.yml`
- Modify: `Makefile` (targets `install` and `uninstall`)

- [ ] **Step 1: Add the install targets.** `PLUGINSDIR ?= $(shell pkg-config --variable=pluginsdir vlc-plugin)`.
  - `install`: `install -Dm644 build/libbouncycone_plugin.so $(DESTDIR)$(PLUGINSDIR)/visualization/libbouncycone_plugin.so`, then `-$(PLUGINSDIR)/../vlc-cache-gen $(PLUGINSDIR)` (only when `DESTDIR` is empty).
  - `uninstall`: remove that file and rerun cache-gen.

- [ ] **Step 2: Verify the install.** Run `sudo make install`, then `vlc --list 2>/dev/null | grep bouncycone`. Expected: one line, with no `VLC_PLUGIN_PATH` needed.

- [ ] **Step 3: Write `README.md`.** It covers:
  - what the plugin is;
  - build deps (Arch: `vlc`; Debian/Ubuntu: `libvlccore-dev libvlc-dev build-essential pkg-config`);
  - `make && sudo make install`;
  - how to turn it on: Tools → Preferences → Show settings: **All** → Audio → *Audio visualizations* → **Bouncy Cone**, or `vlc --audio-visual=bouncycone song.mp3`;
  - why it's not in the Audio menu (VLC 3 hard-codes that list);
  - VLC 3 only and Linux only for now;
  - that the cone image comes from your VLC install;
  - a placeholder for a GIF.

- [ ] **Step 4: Add the CI workflow.** `.github/workflows/build.yml` runs on push, PR and tags `v*`, on `ubuntu-latest`. It installs `libvlccore-dev libvlc-dev pkg-config build-essential`, runs `make test && make`, uploads `build/libbouncycone_plugin.so` as an artifact, and on `v*` tags attaches it to the release with `softprops/action-gh-release@v2`.

- [ ] **Step 5: Check the workflow locally.** Run `python3 -c "import yaml,sys;yaml.safe_load(open('.github/workflows/build.yml'))"`. Expected: no output, exit 0.

- [ ] **Step 6: Commit** `docs: README, licence, install and CI`.
