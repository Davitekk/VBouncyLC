# Bouncy Cone

A silly [VLC](https://www.videolan.org/vlc/) 3.x visualization plugin: VLC's
own traffic cone hops to the beat of whatever you are playing. Squash,
stretch, repeat.

A small cone sits in the middle of a black screen. After a few seconds of
music it locks onto the song's tempo and bounces in place on every beat. If
you want more, turn on the dance: the cone then hops in a V, from the centre
to the left, back through the centre and over to the right.

<!-- TODO: add docs/bouncy-cone.gif and show it here:
![Bouncy Cone](docs/bouncy-cone.gif) -->

## Requirements

- VLC **3.x** (not VLC 4), installed from your distribution's packages
  (pacman, apt, dnf, ...). The Snap and Flatpak builds of VLC are sandboxed
  and won't load plugins from your system.
- Linux only for now (Windows is planned)

Build dependencies:

- Arch: `vlc`
- Debian/Ubuntu: `libvlccore-dev libvlc-dev build-essential pkg-config`

## Install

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
| Dance left and right | off | Hop in a V between the centre and both sides instead of bouncing in place |
| Frame rate | 60 (24 to 120) | Frames per second. VLC 3 often cannot show more than about 60 and skips frames above that, so 60 with motion blur usually looks smoother |
| Motion blur | off | Blur the cone along its motion, like a camera |
| Motion blur strength | 1.0 (0.25 to 4) | Length of the blur trail: 1 is half a frame at 60 fps, 4 is two frames |

Or from the command line:

```sh
vlc --audio-visual=bouncycone --bouncycone-intensity=1.5 --bouncycone-size=150 song.mp3
vlc --audio-visual=bouncycone --bouncycone-dance song.mp3
```

Changes apply from the next track.

### Why isn't it in Audio → Visualizations?

VLC 3 hard-codes that menu in its core, so third-party plugins can't add
themselves to it. The preferences route above is the way in.

## About the cone

The cone is VLC's real icon, read at runtime from your own VLC install
(`/usr/share/icons/hicolor/256x256/apps/vlc.png`). Nothing from VideoLAN ships
in this repository. If the icon is missing, a drawn fallback cone appears
instead.

## Licence

LGPL-2.1-or-later, see [LICENSE](LICENSE).

VLC and the VLC cone are trademarks of VideoLAN. This project is not
affiliated with or endorsed by VideoLAN.
