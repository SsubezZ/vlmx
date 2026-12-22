vlmx(1)

# NAME

vlmx - Wayland layer-shell volume mixer

# SYNOPSIS

*vlmx* [_OPTIONS_]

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

# OPTIONS

*-h*, *--help*
	Show usage information.

*-v*, *--version*
	Show the version.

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
