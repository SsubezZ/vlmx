vlmx(1)

# NAME

vlmx - Wayland layer-shell volume mixer

# SYNOPSIS

*vlmx* [_OPTIONS_]

*vlmx* _sink_|_source_ *up*|*down* [_percent_]

*vlmx* _sink_|_source_ *mute* *toggle*|*on*|*off*

# DESCRIPTION

*vlmx* is a small overlay volume mixer for Wayland compositors that support
*wlr-layer-shell*. It shows the default output (sink), one row per application
playback stream, the default input (source), and one row per recording stream,
plus optional previous, play/pause and next buttons in playback stream rows
for MPRIS players.

*vlmx* is a one-shot process. Running *vlmx* opens the mixer on an ephemeral
layer surface; running *vlmx* again while it is open sends a close request to
the running instance over its Unix socket and exits. The mixer process exits
when the overlay is dismissed with Escape, by clicking the backdrop, when the
compositor closes the layer surface, when the inactivity timeout configured by
*timeout* in *vlmx*(5) elapses, or when it receives *SIGINT*, *SIGTERM*, or
*SIGQUIT*.

The *sink* and *source* commands show the mixer and adjust or mute the default
output or input. If the mixer is already open, the command is forwarded to the
running instance, which applies it without spawning another panel, refreshes
its display, applies any configuration options given with the command, and
resets its inactivity timeout. Options may be placed before or after the
command. Volume adjustments default to *volume-step* and are clamped between 0
and the configured *max-volume-sink* or *max-volume-source*.

# COMMANDS

*sink*|*source* *up*|*down* [_percent_]
	Raise or lower the default output or input volume by _percent_ points
	(default *volume-step*).

*sink*|*source* *mute* *toggle*|*on*|*off*
	Toggle or set the mute state of the default output or input.

# OPTIONS

*-h*, *--help*
	Show usage information.

*-v*, *--version*
	Show the version.

*--config* _path_, *--config*=*path*
	Read configuration from _path_ instead of the default configuration
	file. A leading *~* is expanded to the home directory. The file must
	exist. The last *--config* option wins, and *SIGHUP* reloads this file.

*--key*=*value*, *--key* _value_
	Override any configuration option documented in *vlmx*(5), for example
	*--anchor=center* or *--scroll-step=10*. Overrides are applied after the
	configuration file, the last value wins, and they remain active when
	*SIGHUP* reloads the file.

# ENVIRONMENT

*WAYLAND_DISPLAY*
	Wayland display to connect to.

*XDG_RUNTIME_DIR*
	Directory containing the control socket, *vlmx.sock*. When unset,
	*/tmp/vlmx-$UID.sock* is used.

*XDG_CONFIG_HOME*, *HOME*
	Used to locate *vlmx/config*; see *vlmx*(5).

# SIGNALS

*SIGHUP*
	Reload the configuration file, reapplying command-line overrides.

*SIGINT*, *SIGTERM*, *SIGQUIT*
	Close the mixer and exit.

# FILES

*$XDG_CONFIG_HOME/vlmx/config*
	Configuration file, or *~/.config/vlmx/config* when *XDG_CONFIG_HOME*
	is unset. The file is optional; built-in defaults are used when it does
	not exist.

*$XDG_RUNTIME_DIR/vlmx.sock*
	Unix socket bound while the mixer is open. A second *vlmx* invocation
	uses it to close the open mixer.

# SEE ALSO

*vlmx*(5)
