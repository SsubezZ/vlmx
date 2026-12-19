vlmx(5)

# NAME

vlmx - configuration file for the vlmx volume mixer

# DESCRIPTION

vlmx reads its configuration from *$XDG_CONFIG_HOME/vlmx/config* (or
*~/.config/vlmx/config* when *XDG_CONFIG_HOME* is unset). The file consists of
one *key=value* pair per line. Empty lines and lines starting with *#* are
ignored. Values may be surrounded by whitespace.

*include*=_path_
	Read additional configuration from _path_. Relative paths are resolved
	against the directory containing the current file, *~* is expanded, and
	shell glob patterns are supported.

Options may be overridden for one run using *--key=value* or *--key value*
arguments to *vlmx*(1), for example *--anchor=center* or *--scroll-step=10*.
Command-line overrides are applied after the file and remain active when
*SIGHUP* reloads it; the last value for an option wins.

# APPEARANCE

*font*=_[family] [style] [size]_
	Pango font description used for all text.

	Default: monospace 11

*width*=_px_
	Total panel width. When 0, the panel width is computed from the label,
	bar and percentage columns. When set, the width is used if it is wider
	than the computed width.

	Default: 0

*max-height*=_px_
	Maximum panel height. When the content is taller than this (or taller
	than the space granted by the compositor), the mixer becomes scrollable
	with the mouse wheel, Page Up/Down, and the arrow keys.

	Default: 0 (no explicit limit)

*padding*=_directional_
	Padding between the border and the content. See *DIRECTIONAL VALUES*.

	Default: 12,16

*margin*=_directional_
	Margin between the panel and the edges of the output.

	Default: 8

*border-size*=_px_
	Border thickness. Set to 0 to disable the border.

	Default: 1

*border-radius*=_directional_
	Corner radii in the order top-left, top-right, bottom-right, bottom-left.

	Default: 8

*background-color*=_color_
	Panel background color.

	Default: #222b30f2

*border-color*=_color_
	Panel border color.

	Default: #3e474cff

*text-color*=_color_
	Default label and percentage text color for rows when *row-text-color*
	is unset.

	Default: #bde6fbff

*row-background-color*=_color_
	Background color of interactive rows, drawn under the hover and selected
	colors. Fully transparent disables it.

	Default: #00000000

*row-text-color*=_color_
	Optional text color override for non-muted labels and percentages in
	interactive rows. When unset, *text-color* is used.

*row-border-color*=_color_
	Color of the border around interactive rows. Fully transparent disables
	it.

	Default: #00000000

*bar-fill-color*=_color_
	Color of the filled part of the volume bar.

	Default: #add3e7ff

*bar-empty-color*=_color_
	Color of the unfilled part of the volume bar.

	Default: #1d262bff

*bar-border-color*=_color_
	Color of the border around volume bars. Fully transparent disables it.

	Default: #00000000

*muted-color*=_color_
	Color used for muted labels, percentages and bar fill.

	Default: #718a96ff

*hover-color*=_color_
	Background color of the hovered row.

	Default: #add3e726

*selected-color*=_color_
	Background color of the keyboard-selected row.

	Default: #add3e740

# MIXER

*show-media-controls*=_0|1_
	Show previous, play/pause and next buttons inside a playback stream
	row, or its application group row, while that row is hovered or
	selected. The buttons control the MPRIS player that best matches the
	row's application through *playerctl*, follow
	*row-background-color*, *row-border-color*, *row-border-size*,
	*row-text-color*/*text-color*, *hover-color* and *selected-color*,
	and use the muted color while no matching player is available. The bar
	shrinks to make room for the buttons; when *show-bar* is disabled, the
	label column shrinks instead.

	Default: 1

*show-bar*=_0|1_
	Draw the volume bar between the label and percentage columns. When
	disabled, no bar space is reserved, rows use only the label and
	percentage columns separated by one *column-spacing* gap, and wheel
	volume adjustment and mute toggling still work over the whole row.

	Default: 1

*bar-width*=_px_
	Width of the volume bar track and fill in pixels. An enabled border is
	added around this width.

	Default: 180

*bar-height*=_px_
	Height of the volume bar track and fill in pixels. An enabled border is
	added around this height and rows expand to fit the total height.

	Default: 8

*bar-radius*=_px_
	Corner radius of the volume bar track and fill in pixels. Values larger
	than half the smaller of *bar-width* and *bar-height* are clamped. An
	enabled border wraps outside this shape with a radius of *bar-radius*
	plus *bar-border-size*.

	Default: 2

*bar-border-size*=_px_
	Thickness of the border drawn around the outside of the volume bar.
	The total bar footprint is *bar-width* plus twice this value and
	*bar-height* plus twice this value. Set to 0 or make *bar-border-color*
	fully transparent to disable the border and reserve no space for it.

	Default: 1

*row-padding*=_directional_
	Padding inside each interactive row, between the row highlight and its
	label, bar and percentage. See *DIRECTIONAL VALUES*.

	Default: 0

*row-border-size*=_px_
	Thickness of the border drawn inside interactive row bounds. It does not
	affect row height or padding. Set to 0 or make *row-border-color* fully
	transparent to disable it.

	Default: 1

*label-width*=_n_
	Width of the label column in character cells. Longer labels are
	ellipsized.

	Default: 15

*long-label-width*=_n_
	Label column width in character cells used whenever any interactive row's
	label is wider than *label-width*. If no row needs more space than
	*label-width*, the normal width is used. Longer titles still scroll when
	hovered or selected if they exceed this width. Set to 0 to keep
	*label-width* always. Values not larger than *label-width* have no effect.

	Default: 0

*auto-label-width*=_0|1_
	Size the label column from the widest label currently shown, including
	the indentation of grouped rows. While enabled, *label-width*,
	*long-label-width* and *active-label-width* are ignored. The width is not
	capped, so a single long title can widen the panel.

	Default: 0

*column-spacing*=_px_
	Horizontal spacing on each side of the bar, between the label and bar
	columns and between the bar and percentage columns. When *show-bar* is
	disabled, it is the gap between the label and percentage columns.
	Percentage and mute text are right-aligned in the column, so the gap
	after the bar grows for shorter values. When *width* is larger than the
	natural width, the extra space is still added before the percentage
	column.

	Default: 0

*row-spacing*=_px_
	Vertical spacing between rows in the same section.

	Default: 2

*section-spacing*=_px_
	Vertical spacing between the playback rows (default sink and playback
	streams) and the capture rows (default source and recording streams).

	Default: 10

*percent-suffix*=_text_
	Text appended to the volume percentage, for example *%*.

	Default: empty

*mute-text*=_text_
	Text shown in the percentage column when a row is muted.

	Default: MUTE

*sink-label*=_text_
	Label for the default output (sink) row.

	Default: VOLUME

*source-label*=_text_
	Label for the default input (source) row.

	Default: Microphone

*volume-step*=_percent_
	Amount by which the mouse wheel and arrow keys change the volume.

	Default: 5

*scroll-step*=_px_
	Distance scrolled per scroll line when the mixer overflows. A typical
	mouse wheel notch reports 1.5 lines.

	Default: 40

*max-volume-sink*=_percent_
	Maximum volume allowed for the default sink row.

	Default: 100

*max-volume-streams*=_percent_
	Maximum volume allowed for playback streams and recording streams.

	Default: 100

*max-volume-source*=_percent_
	Maximum volume allowed for the default source row.

	Default: 100

	The bar fill shows volume divided by the max-volume setting for the row's
	category, clamped to 0-100%, and dragging the bar maps across the full
	range up to that category's limit. Wheel and keyboard adjustments clamp
	at the same per-category limit.

*close-on-click-outside*=_0|1_
	Create a full-screen transparent backdrop and hide the mixer when it is
	clicked. When disabled, no backdrop is created and clicks outside the
	panel go to the windows below.

	Default: 1

*keybinds*=_0|1_
	Take exclusive keyboard focus while the mixer is open so keyboard
	shortcuts work. Set to 0 to leave keyboard focus with the active window;
	mouse controls and wheel adjustment still work.

	Default: 1

*timeout*=_milliseconds_
	Exit automatically when the mixer has been visible for this long without
	any keyboard or pointer input. Key presses (including held-key repeats),
	pointer motion and entry, button presses, and wheel events reset the
	countdown. Set to 0 to disable the timeout.

	Default: 0

*show-sink*=_0|1_
	Show the default sink row.

	Default: 1

*show-streams*=_0|1_
	Show application playback streams.

	Default: 1

*group-streams*=_0|1_
	Group playback streams from the same application under a parent row.
	The parent row shows the highest child volume and controls the volume
	or mute of every child at once; child rows remain individually
	adjustable. Only the parent row shows media controls. Group members
	share one outer border, and child labels are indented inside the
	configured label width. When an application has a single stream, that
	row acts as its own parent.

	Also draw the default sink row together with its playback stream rows,
	and the default source row together with its recording stream rows,
	each inside one shared outer border. Device rows keep controlling
	their own device volume, and stream rows remain individually
	adjustable; application groups keep their own inner grouping inside
	the sink border. Device groups are only drawn when the device and at
	least one of its streams are shown. Set to 0 to keep every stream as a
	separate row and draw each device and stream with its own border.

	Default: 1

*stream-hold-ms*=_milliseconds_
	Keep a playback stream's row for this long after the stream disappears
	from the audio server, for example while a browser pauses playback and
	recreates the stream on resume. While a matching MPRIS media player is
	still running, the row is kept until that player exits, mirroring the
	persistent media widget used by swaync. During the hold the row stays
	in place (dimmed, showing PAUSED) so the panel does not resize or jump,
	and the selection is restored to the same stream when it comes back.
	Set to 0 to remove rows immediately.

	Default: 1500

*show-source*=_0|1_
	Show the default source (microphone) row.

	Default: 1

*show-source-streams*=_0|1_
	Show recording streams (source outputs).

	Default: 1

*wheel-adjusts-volume*=_0|1_
	When the pointer is over any part of an interactive row, the mouse wheel
	adjusts that row's volume. Otherwise the wheel scrolls the row list. Set
	to 0 to make the wheel always scroll the list.

	Default: 1

# LAYOUT

*output*=_name_
	Show the mixer on the named Wayland output. If empty, the compositor
	places it on the currently focused output.

	Default: empty

*layer*=background|bottom|top|overlay
	Layer-shell layer used by the mixer.

	Default: overlay

*anchor*=center|top-left|top-center|top-right|bottom-left|bottom-center|bottom-right|center-left|center-right
	Anchor point of the panel on the output.

	Default: center

# COLORS

Colors are specified as *#rrggbb* or *#rrggbbaa*. The alpha component is
optional and defaults to fully opaque.

# DIRECTIONAL VALUES

Directional values accept one to four comma-separated integers, interpreted
like CSS margins:

- 1 value: top, right, bottom, left
- 2 values: vertical, horizontal
- 3 values: top, horizontal, bottom
- 4 values: top, right, bottom, left

For *border-radius*, the four values are top-left, top-right, bottom-right and
bottom-left.

# CONTROLS

- Left click a media control button in a stream or application group row:
  previous, play/pause, or next for the matching MPRIS player. The buttons
  appear while the row is hovered or selected, and the play/pause icon
  reflects the current playback state.
- Drag or scroll on an application group row: set the volume of every child
  stream. Left click outside its bar: mute or unmute every child stream.
- Left click or drag on a bar: set the row's volume across 0..the limit
  configured for that row's category.
- Left click anywhere on a row outside the bar (or anywhere on the row
  when *show-bar* is disabled): select the row and toggle mute on release.
- Middle click on a row: toggle mute.
- Hovering or selecting a row with a truncated label scrolls it to reveal
  the full text; in *App — Media* labels the app prefix stays fixed and only
  the media part scrolls.
- Mouse wheel over any part of a row: adjust that row's volume.
- Mouse wheel elsewhere: scroll the list (or everywhere when
  *wheel-adjusts-volume* is 0).
- Up/Down or *k*/*j*: select a row. Left/Right or *h*/*l*: adjust volume
  (hold Shift for 1% steps). *m*: toggle mute on the selected row.
  Space: play/pause. *comma*/*period*: previous/next track.
  Page Up/Page Down: scroll. Home/End: scroll to top/bottom.
- Holding an arrow, *k*/*j*/*h*/*l*, or Page Up/Page Down repeats the
  action.
- Escape or left click on the backdrop: dismiss the mixer and exit.

# EXAMPLES

	# ~/.config/vlmx/config
	font=monospace 11
	width=0
	padding=12,16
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
	percent-suffix=
	anchor=center
	close-on-click-outside=1

# SEE ALSO

*vlmx*(1)
