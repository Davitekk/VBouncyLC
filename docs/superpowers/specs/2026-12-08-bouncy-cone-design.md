# Bouncy Cone — design

## Intent
A silly VLC visualizer: an orange traffic cone that jumps in time with the music, very bouncily.
Published in a public GitHub repo so anyone can grab it. Fun first; no feature creep.

## Goals
- A VLC 3.x visualization plugin named **Bouncy Cone** (module name `bouncycone`).
- The cone hops on beats: bigger beat → higher jump. Cartoon physics: stretch on take-off,
  squash on landing, a wobble after. Exaggerated — "very bouncy" is the success test.
- Linux build first: `make && sudo make install`, plus a prebuilt `.so` on GitHub Releases.

## Non-goals (for now)
- An entry in the **Audio → Visualizations** menu. VLC 3 hard-codes that list in its core,
  so a plugin can't add itself (decided: option 1 below).
- Windows build (planned next, via MinGW cross-compile against VLC's Windows SDK).
- VLC 4 (different plugin API), 3D/OpenGL, settings/options UI.

## Anti-goals
- Crashing or stuttering VLC playback.
- Bounces visibly out of sync with the music.
- Shipping VideoLAN's logo artwork in the repo or release (it is borrowed from the user's own
  VLC install at runtime instead — see Drawing).

## How it is turned on (decided)
Tools → Preferences → Show settings: **All** → Audio → *Audio visualizations* → **Bouncy Cone**.
Or from a terminal: `vlc --audio-visual=bouncycone song.mp3`. The README explains both.

## Approaches
- **A. Native C plugin, 2D cone drawn in software — picked, Linux first.** One small C file,
  no extra dependencies, portable to Windows later.
- B. Native C plugin, OpenGL 3D cone (like VLC's `glspectrum`): prettier, ~3× the code and
  platform-specific GL window handling. Too much for a silly project.
- Ruled out: Lua extension (can't read audio or draw), projectM preset (no own entry).

## Design
- **Plugin shape:** a VLC 3 `visualization` module (an audio filter that takes float32
  samples, passes them through unchanged, and requests its own video output), like the
  in-tree `visual` / `glspectrum` modules.
- **Beat detection:** low-pass the samples to get bass energy per audio block; a beat is
  energy well above its recent running average, with a short cooldown so one kick = one jump.
  Kept as plain functions with no VLC dependency so a small self-check program can test
  them with a synthetic kick-drum signal.
- **Bounce physics:** vertical position + velocity with gravity; a beat adds upward velocity
  scaled by beat strength; squash/stretch is a damped spring driven by take-off and landing.
- **The cone looks exactly like VLC's (decided):** at start-up the plugin loads the real cone
  icon already installed with VLC (`/usr/share/icons/hicolor/256x256/apps/vlc.png`), decoded
  with VLC's own image API (`vlc_image.h`), so no image ships with the plugin and no new
  dependency is added. If that file is missing, it falls back to a simple code-drawn orange
  striped cone so it never shows nothing.
- **Drawing:** RGB32 frames (~640×480) drawn in software: dark background, soft floor shadow
  that shrinks while the cone is in the air, and the cone image alpha-blended on top, scaled
  per frame for squash/stretch (wider+shorter on landing, taller+thinner in the air).
  Frames are timestamped from the audio so VLC keeps them in sync.
- **Build/install:** Makefile using `pkg-config vlc-plugin`; `make install` copies into VLC's
  plugin dir and refreshes VLC's plugin cache.
- **Repo:** LGPL-2.1-or-later (matches VLC's core), README with a GIF, GitHub Actions
  building the Linux `.so` on each tag and attaching it to the release.

## My calls (correct any)
- Icon lookup path hard-coded for Linux; Windows will need its own source for the image
  (probably bundling it, with the licence question checked then).
- Module name `bouncycone`, licence LGPL-2.1+, frame size 640×480 fixed.
- Beat detector tuning (thresholds, cooldown) and physics constants are the builder's,
  tuned by ear/eye until it's ridiculous.
