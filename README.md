# vlmx

A small, standalone Wayland volume mixer drawn with Cairo/Pango on a
`wlr-layer-shell` surface. It has no GTK or Qt dependency and is configured
with a simple mako-style `key=value` file.

```
VOLUME         0000000000---------  50

Librewolf      0000000------------  40
Spotify        0000000------------  40
Amberol        0000000------------  40

Microphone     00000--------------  30
```

The default output is shown as `VOLUME`, each application playback stream gets
its own row, and the default input is shown as `Microphone`. Rows update live
through PipeWire/PulseAudio subscriptions.

## Features

- Centered toggleable overlay with a dimmed full-screen backdrop
- Default sink, one row per stream, and default source rows
- Per-row volume bars and right-aligned percentages
- Click/drag bars, mouse wheel volume and scrolling, mute toggling
- Keyboard navigation: Up/Down to select, Left/Right to adjust, `m` to mute
- Shift+Left/Right for 1% fine steps
- Escape or clicking the backdrop hides the mixer
- Live updates from PipeWire/PulseAudio
- Optimistic overrides so dragging and scrolling feel immediate
- Daemon with a Unix socket, auto-started by `vlmx show`/`vlmx toggle`
- Optional font, width, max-height, padding, margin, border, colors, labels,
  bar characters, spacing, steps, layers, anchors, and output selection
- `include` directive for splitting configuration up
- `SIGHUP` / `vlmx reload` for configuration reloads

## Dependencies

- meson, ninja, a C11 compiler
- wayland-client, wayland-protocols, wayland-scanner
- cairo, pango, pangocairo
- libpulse (PulseAudio or PipeWire's pipewire-pulse)
- scdoc (optional, for building man pages)

## Build and install

```sh
meson setup build
meson compile -C build
# optionally:
meson install -C build
```

Run it directly from the build directory with `./build/vlmx`, or from `PATH`
after installing. Meson installs `vlmx`, `vlmx(1)`, and `vlmx(5)`.

## Usage

```sh
vlmx                 # toggle (starts the daemon if needed)
vlmx show
vlmx hide
vlmx reload
vlmx status
vlmx quit
vlmx daemon          # foreground daemon for debugging or a service manager
```

The daemon listens on `$XDG_RUNTIME_DIR/vlmx.sock` and keeps a single
instance. `toggle` and `show` spawn a detached daemon automatically if none is
running. `hide` and `quit` succeed silently when there is no daemon.

If you prefer to manage the daemon yourself, a systemd user unit example is in
`contrib/vlmx.service`; adjust the binary path for your install prefix.

## Controls

| Input | Action |
| --- | --- |
| Left click / drag on a bar | Set that row's volume (maps to 0-100%) |
| Wheel over a bar or percentage | Adjust that row's volume by `volume-step` |
| Wheel elsewhere | Scroll the list when it overflows |
| Left click on a percentage | Toggle mute for that row |
| Middle click on a row | Toggle mute for that row |
| Left click on a label | Select the row |
| Up / Down | Select previous / next row |
| Left / Right | Adjust selected row's volume (Shift: 1% steps) |
| `m` | Toggle mute for the selected row |
| Page Up / Page Down | Scroll the list |
| Home / End | Scroll to the top / bottom |
| Escape | Hide the mixer |
| Left click on the backdrop | Hide the mixer |

Wheel volume and keyboard adjustments can raise volume up to `max-volume`
(default 200). The bar itself stays full above 100%, while the percentage
continues to show the actual value.

## Configuration

The configuration file is optional and lives at:

```
$XDG_CONFIG_HOME/vlmx/config
~/.config/vlmx/config        # when XDG_CONFIG_HOME is unset
```

Start from `examples/config` or see `doc/vlmx.5.scd` / `man 5 vlmx`. A minimal
example:

```
font=monospace 11
width=0
padding=12,16
margin=8
border-size=1
border-radius=8
background-color=#1d2021f2
border-color=#504945ff
text-color=#ebdbb2ff
bar-fill-color=#fabd2fff
bar-empty-color=#504945ff
muted-color=#7c6f64ff
backdrop-color=#00000080
sink-label=VOLUME
source-label=Microphone
bar-size=19
bar-fill-char=0
bar-empty-char=-
label-width=15
volume-step=5
max-volume=200
anchor=center
close-on-click-outside=1
```

Set `max-height` to limit the panel height; content taller than the panel is
clipped and becomes scrollable. `width` larger than the natural width adds
space between the bar column and the right-aligned percentage column.

Invalid options are reported on stderr and skipped; the rest of the file still
applies. Reload a running daemon with `vlmx reload` or `SIGHUP`.

## Files

- `doc/vlmx.1.scd` - command-line and daemon documentation
- `doc/vlmx.5.scd` - configuration reference
- `examples/config` - commented example configuration
- `contrib/vlmx.service` - systemd user service example
