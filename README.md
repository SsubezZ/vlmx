# vlmx

A small, standalone Wayland volume mixer on a `wlr-layer-shell` surface.

<p align="center">
<img width="524" height="335" alt="vlmx" src="https://github.com/user-attachments/assets/80db907f-020e-444f-a425-c75daac2427a" />
</p>

## Dependencies

```
- cairo, pango, pangocairo
- libpulse
- libplayerctl (+ glib/gio)
- PipeWire (pipewire-pulse) or PulseAudio
```

## Build and install
Arch Linux ([AUR](https://aur.archlinux.org/packages/vlmx-git)):
  ```bash
  yay -S vlmx-git
```
Manually:

  ```sh
meson setup build
meson compile -C build
# optionally:
meson install -C build
```

## Usage

```sh
vlmx
vlmx --anchor=top-right --scroll-step=10
vlmx sink up 5
vlmx source mute toggle
```

The `sink`/`source` commands show the mixer while adjusting the default
output/input: `up|down [percent]` and `mute toggle|on|off`. If the mixer is
already open, the command updates the existing instance, applies any options
given with it (such as `--show-sink=1 --show-source=0`), and resets its
inactivity timeout. Options can appear before or after the command, for example
`vlmx sink up 5 --timeout=1500`.

## Controls

| Input | Action |
| --- | --- |
| Click / drag bar, scroll row | Set volume |
| Click row |  Toggle mute |
| Middle click row | Toggle mute |
| Up / Down, `k` / `j` | Select row |
| Left / Right, `h` / `l` | Volume |
| `m` | Mute |
| Space | Play/pause |
| `,` / `.` | Previous / next track |
| Escape / click outside | Exit |

## Configuration

The configuration file is optional and lives at:

```
$XDG_CONFIG_HOME/vlmx/config
~/.config/vlmx/config        # when XDG_CONFIG_HOME is unset
```

Start from `examples/config` or see `doc/vlmx.5.scd` / `man 5 vlmx`.
