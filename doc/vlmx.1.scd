vlmx(1)

# NAME

vlmx - Wayland layer-shell volume mixer

# SYNOPSIS

*vlmx* [_COMMAND_]

# DESCRIPTION

*vlmx* is a small overlay volume mixer for Wayland compositors that support
*wlr-layer-shell*. It shows the default output (sink), one row per application
playback stream, and the default input (source).

With no arguments, *vlmx toggle* is run. The first *show* or *toggle* starts a
background daemon automatically if none is running.

# COMMANDS

*toggle*
	Show the mixer if it is hidden, or hide it if it is visible. This is the
	default command.

*show*
	Show the mixer, starting the daemon if needed.

*hide*
	Hide the mixer. Succeeds silently when no daemon is running.

*reload*
	Reload the configuration file in a running daemon.

*status*
	Print whether the mixer is *visible*, *hidden*, or *not running*. Exits
	non-zero when the daemon is not running.

*quit*
	Stop the daemon. Succeeds silently when no daemon is running.

*daemon*
	Run the daemon in the foreground. This is useful for debugging and for
	service managers.

*-h*, *--help*
	Show usage information.

*-v*, *--version*
	Show the version.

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
	Reload the configuration file.

*SIGINT*, *SIGTERM*, *SIGQUIT*
	Stop the daemon.

# FILES

*$XDG_CONFIG_HOME/vlmx/config*
	Configuration file, or *~/.config/vlmx/config* when *XDG_CONFIG_HOME*
	is unset. The file is optional; built-in defaults are used when it does
	not exist.

*$XDG_RUNTIME_DIR/vlmx.sock*
	Unix socket used to control a running daemon.

# SEE ALSO

*vlmx*(5)
