# Bouncy Cone

A silly [VLC](https://www.videolan.org/vlc/) 3.x visualization plugin: VLC's
own traffic cone hops to the beat of whatever you are playing. Boing boing :3

A small cone sits in the middle of a black screen. After a few seconds of
music it locks onto the song's tempo and bounces in place on every beat. If
you want more, turn on **V Bounce**: the cone then hops in a V, from the centre
to the left, back through the centre and over to the right. It can also mix
the two at random, wobble like jelly, and cycle through the rainbow.

<p align="center"><img src="docs/bouncy-cone.gif" alt="VLC's cone hopping in a V to the beat, with motion blur" width="560"></p>
<p align="center"><sub>V Bounce on, motion blur on, intensity 1.5, recorded from VLC.</sub></p>

## Requirements

- VLC **3.x** (not VLC 4: VLC plugins only load in the VLC version they were
  built for).
- **Linux:** VLC installed from your distribution's packages (pacman, apt, dnf,
  ...). The Snap and Flatpak builds of VLC are sandboxed and won't load plugins
  from your system.
- **Windows:** 64-bit VLC 3 (the default download), Windows 10 or 11 (Windows
  7/8 work with the Universal C Runtime update installed).

Build dependencies (Linux):

- Arch: `vlc`
- Debian/Ubuntu: `libvlccore-dev libvlc-dev build-essential pkg-config`

## Install on Windows

1. Download `libbouncycone_plugin.dll` from the
   [latest release](../../releases/latest).
2. Copy it into VLC's `plugins\visualization` folder, usually
   `C:\Program Files\VideoLAN\VLC\plugins\visualization` (Windows will ask for
   administrator permission).
3. Refresh VLC's plugin list: open a Command Prompt **as administrator** and run

   ```bat
   "C:\Program Files\VideoLAN\VLC\vlc-cache-gen.exe" "C:\Program Files\VideoLAN\VLC\plugins"
   ```

4. Turn it on as described below.

To build the DLL yourself, cross-compile it on Linux with MinGW-w64
(`mingw-w64-gcc` on Arch, `gcc-mingw-w64-x86-64` on Debian/Ubuntu) and the VLC
plugin headers: `make windows` writes `build/win/libbouncycone_plugin.dll`.

## Install on Linux

```sh
make && sudo make install
```

`make install` copies the plugin into VLC's `visualization` plugin directory
and refreshes VLC's plugin cache. `sudo make uninstall` removes it again.

To try it without installing:

```sh
make
VLC_PLUGIN_PATH=$PWD/build vlc --reset-plugins-cache --audio-visual=bouncycone song.mp3
```

## Turn it on

In VLC: **Tools → Preferences → Show settings: All → Audio →
*Audio visualizations* → Bouncy Cone**.

Or from the command line:

```sh
vlc --audio-visual=bouncycone song.mp3
```

To turn it off, set *Audio visualizations* back to **Disable**.

## Settings

Find them under **Tools → Preferences → Show settings: All → Audio →
Visualizations → Bouncy Cone**:

| Setting | Default | What it does |
| --- | --- | --- |
| Bounce intensity | 1.0 (0.25 to 10) | How high the cone hops and how wide it dances. The cone always stays in the picture, so past about 3 (at the default size) it is already hopping to the top |
| Cone size (%) | 100 (50 to 200) | Cone size relative to VLC's own centred cone |
| Jelly Physics Amplifier | 1.0 (0 to 4) | How squishy the cone is: 1 is normal, 0 is rigid, higher squashes and stretches more and wobbles longer after each landing |
| V Bounce | off | Hop in a V between the centre and both sides instead of bouncing in place (called *Dance left and right* before 1.2) |
| Mix bounce and V Bounce | off | Switch at random between bouncing in place and the V Bounce, every 4 beats |
| Frame rate | 60 (24 to 120) | Frames per second. VLC 3 often cannot show more than about 60 and skips frames above that, so 60 with motion blur usually looks smoother |
| RGB cone | off | Cycle the cone's colour through the rainbow |
| RGB speed | 1.0 (0.1 to 10) | How fast the colours change: 1 goes round the rainbow every 4 seconds, 2 twice as fast |
| Motion blur | off | Blur the cone along its motion, like a camera |
| Motion blur strength | 1.0 (0.25 to 4) | Length of the blur trail: 1 is half a frame at 60 fps, 4 is two frames |
| Tempo check interval (s) | 2 (0.1 to 60) | How often the song's tempo is checked again. Shorter follows tempo changes sooner, longer keeps the beat steadier. Each check looks at the last 10 s of music, so a new tempo still takes a few seconds to show |
| Use the song's main tempo | off | Bounce to the tempo the song has had most so far instead of the latest one, so short sections at another tempo don't change it. VLC only hears the song as it plays, so it settles in the first 10 to 20 seconds |

> **About high frame rates:** setting the frame rate above 60 usually does **not** give you
> that many frames on screen. VLC 3 shows a new picture only once the previous one has
> finished drawing (copying the big picture to the graphics card and waiting for the
> screen to refresh), plus a few milliseconds of safety margin. At 120 fps each frame gets
> about 8 ms, which is often not enough, so VLC quietly skips frames and the bounce can look
> *choppier* than at 60 (on a 180 Hz screen, 180 fps looked like about 40). The plugin
> can't change how VLC shows pictures. For the smoothest result use **60 fps with Motion
> blur on**.

Or from the command line:

```sh
vlc --audio-visual=bouncycone --bouncycone-intensity=1.5 --bouncycone-size=150 song.mp3
vlc --audio-visual=bouncycone --bouncycone-dance song.mp3
vlc --audio-visual=bouncycone --bouncycone-mix --bouncycone-jelly=3 --bouncycone-rgb song.mp3
```

Changes apply from the next track.

## About the cone

The cone is VLC's real icon, read at runtime from your own VLC install: on
Linux `/usr/share/icons/hicolor/256x256/apps/vlc.png`, on Windows the icon
inside `vlc.exe`. The plugin itself ships no VideoLAN artwork; the demo GIF
above is a recording of it running. The VLC cone logo is a trademark of
VideoLAN, which allows its normal use with open-source software. If the icon is missing, a drawn fallback cone appears
instead.

## FAQ

### VLC jumps in front of other windows when the next song starts

That's a VLC setting, not the plugin: VLC brings its window to the front whenever
a video starts, and it starts the visualization again for every song (its own
visualizations do the same). To stop it: **Tools → Preferences → Show settings:
All → Interface → Main interfaces → Qt → *When to raise the interface* →
Never**, then **Save**. Or from the command line: `--qt-auto-raise=0`.

### Why isn't it in Audio → Visualizations?

VLC 3 hard-codes that menu in its core, so third-party plugins can't add
themselves to it. Use the preference in [Turn it on](#turn-it-on) instead.

### Bouncy Cone isn't in the list of visualizations

Check that you have VLC **3.x** (Help → About), that the file is in
`plugins/visualization`, and that you ran `vlc-cache-gen` afterwards. On
Windows, make sure your VLC is 64-bit.

### The cone doesn't bounce

It waits for a steady beat. Speech, quiet intros and music without drums leave
it resting, on purpose. Once it has found a song's tempo it keeps it, even
through quiet parts.

### Does it work with VLC 4?

No. VLC plugins only load in the VLC version they were built for, and this one
is built for VLC 3.

### I see a plain orange cone instead of VLC's cone

The plugin couldn't find VLC's icon (see [About the cone](#about-the-cone)), so
it drew its own cone.

## Licence

LGPL-2.1-or-later, see [LICENSE](LICENSE).

VLC and the VLC cone are trademarks of VideoLAN. This project is not
affiliated with or endorsed by VideoLAN.
