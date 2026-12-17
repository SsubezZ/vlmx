# vlmx

A small, standalone Wayland volume mixer drawn with Cairo/Pango on a
`wlr-layer-shell` surface. It has no GTK or Qt dependency and is configured
with a simple mako-style `key=value` file.

```
VOLUME         ██████████░░░░░░░░░░  50

Librewolf      ████████░░░░░░░░░░░░  40
Spotify        ████████░░░░░░░░░░░░  40
Amberol        ████████░░░░░░░░░░░░  40

Microphone     ██████░░░░░░░░░░░░░░  30
```

The default output is shown as `VOLUME`, each application playback stream gets
its own row, the default input is shown as `Microphone`, and recording streams
get their own rows. Rows update live through PipeWire/PulseAudio
subscriptions.

## Features

- One-shot rofi-style toggle: run `vlmx` to open, run it again to close
- Centered overlay with a transparent click-catching backdrop
- Default sink, one row per playback stream, default source, and one row per
  recording stream
- Application group rows for multi-stream apps, with a shared border,
  indented children, a parent volume/mute control, and previous,
  play/pause and next buttons
- Per-stream rows stay individually adjustable, with the media buttons shown
  only while the stream or group row is hovered or selected
- Continuous pixel-based Cairo volume bars and percentages placed after the bar
- Click/drag bars, row-wide mouse wheel volume, scrolling, mute toggling
- Keyboard navigation: Up/Down to select, Left/Right to adjust, `m` to mute
- Held arrow and Page Up/Down keys repeat while pressed
- Shift+Left/Right for 1% fine steps
- Escape, clicking the backdrop, or closing the layer dismisses the mixer
- Live updates from PipeWire/PulseAudio
- Stream labels combine app and media names, with duplicate labels numbered;
  truncated media titles scroll after the fixed app prefix when hovered or
  selected, optionally using a wider label column when any row needs it
- Optimistic overrides so dragging and scrolling feel immediate
- Optional font, width, max-height, padding, margin, border, colors, labels,
  bar visibility, dimensions, radius and border thickness, row padding and border size,
  spacing, steps, layers, anchors, and output selection
- Command-line configuration overrides such as `--anchor=center`
- `include` directive for splitting configuration up
- `SIGHUP` reloads the configuration while the mixer is open

## Dependencies

- meson, ninja, a C11 compiler
- wayland-client, wayland-protocols, wayland-scanner
- cairo, pango, pangocairo
- libpulse (PulseAudio or PipeWire's pipewire-pulse)
- playerctl (libplayerctl) and MPRIS players for the media buttons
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
vlmx                 # open the mixer, or close it if already open
vlmx --anchor=center --scroll-step=10
```

`vlmx` is a one-shot process: it opens the overlay and exits when the mixer
is dismissed. While it is open, a second `vlmx` invocation talks to the
running instance over `$XDG_RUNTIME_DIR/vlmx.sock` and tells it to close.
Escape, clicking the backdrop, or the compositor closing the layer also
dismiss the mixer and exit the process.

Any option from `vlmx(5)` can be overridden on the command line with
`--key=value` or `--key value`, for example `vlmx --anchor=center
--scroll-step=10`. Overrides are applied after the configuration file, the
last value wins, and they remain active across `SIGHUP` reloads. `vlmx` also
accepts `-h`/`--help` and `-v`/`--version`; it has no other daemon commands.
There is no systemd service to install.

## Controls

| Input | Action |
| --- | --- |
| Left click a media button | Previous, play/pause, or next for the matching MPRIS player |
| Left click / drag on a bar | Set that row's volume (maps to 0..its `max-volume-*` limit) |
| Wheel over a row | Adjust that row's volume by `volume-step` |
| Drag / wheel on an app group row | Set every child stream's volume |
| Wheel elsewhere | Scroll the list when it overflows |
| Left click elsewhere on a row | Select the row and toggle mute on release |
| Left click an app group row | Mute or unmute every child stream |
| Middle click on a row | Toggle mute for that row |
| Up / Down or `k` / `j` | Select previous / next row (hold to repeat) |
| Left / Right or `h` / `l` | Adjust selected row's volume (Shift: 1% steps; hold to repeat) |
| `m` | Toggle mute for the selected row |
| Space | Play/pause for the selected row's media player |
| `,` / `.` | Previous / next track for the selected row's media player |
| Page Up / Page Down | Scroll the list (hold to repeat) |
| Home / End | Scroll to the top / bottom |
| Escape | Dismiss the mixer and exit |
| Left click on the backdrop | Dismiss the mixer and exit |

Volume limits are configured per row category with `max-volume-sink`,
`max-volume-streams`, and `max-volume-source`; each defaults to 100.
`max-volume-streams` applies to both playback streams and recording streams.
The bar fill shows `volume / max-volume-*` clamped to 0-100%, dragging maps
the bar across 0..`max-volume-*`, and wheel and keyboard adjustments clamp at
that category's limit. The percentage column always shows the actual volume
value; above the limit the bar stays full.

With `wheel-adjusts-volume=1` (the default), the wheel over any part of an
interactive row adjusts that row's volume; the wheel outside rows scrolls an
overflowing list. Set `wheel-adjusts-volume=0` to make the wheel always scroll
the list. Set `show-bar=0` to hide volume bars while keeping labels,
percentages, and row-wide wheel volume control.

When an application briefly drops a playback stream (for example a browser
recreating it when playback resumes), vlmx keeps that row for
`stream-hold-ms` milliseconds (default 1500) so the panel does not resize or
jump and the selection returns to the same stream. Held rows are dimmed and
show `PAUSED`. While a matching MPRIS media player is still running, the row
is kept until that player exits, mirroring swaync's persistent media widget.
Set `stream-hold-ms=0` to remove rows immediately.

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
background-color=#222b30f2
border-color=#3e474cff
text-color=#bde6fbff
row-background-color=#00000000
row-border-color=#00000000
bar-fill-color=#add3e7ff
bar-empty-color=#1d262bff
bar-border-color=#00000000
muted-color=#718a96ff
sink-label=VOLUME
source-label=Microphone
show-media-controls=1
show-bar=1
bar-width=180
bar-height=8
bar-radius=2
bar-border-size=1
row-padding=0
row-border-size=1
label-width=15
long-label-width=0
column-spacing=0
volume-step=5
max-volume-sink=100
max-volume-streams=100
max-volume-source=100
anchor=center
close-on-click-outside=1
```

Set `max-height` to limit the panel height; content taller than the panel is
clipped and becomes scrollable. `width` larger than the natural width adds
space between the bar column and the percentage column.

Invalid options are reported on stderr and skipped; the rest of the file still
applies. Send `SIGHUP` to the running process to reload configuration.

## Files

- `doc/vlmx.1.scd` - command-line documentation
- `doc/vlmx.5.scd` - configuration reference
- `examples/config` - commented example configuration
