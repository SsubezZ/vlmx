#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <time.h>
#include <unistd.h>

#include "vlmx.h"

#ifndef VLMX_VERSION
#define VLMX_VERSION "0.1.0"
#endif

uint64_t vlmx_now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

static void usage(FILE *out) {
	fprintf(out,
		"Usage: vlmx [OPTIONS]\n"
		"       vlmx sink|source up|down [AMOUNT]\n"
		"       vlmx sink|source mute toggle|on|off\n"
		"\n"
		"Show the volume mixer, close it when run again, or show it while\n"
		"adjusting the default sink/source volume or mute. AMOUNT defaults to\n"
		"volume-step. Options may appear before or after the command.\n"
		"\n"
		"Options:\n"
		"  -h, --help        Show this help\n"
		"  -v, --version     Show the version\n"
		"  --config PATH     Use PATH instead of the default config file\n"
		"  --config=PATH     Same as --config PATH\n"
		"  --key=value       Override a vlmx(5) configuration option\n"
		"  --key value       Same as --key=value\n");
}

static void wait_for_initial_audio(struct vlmx_state *state) {
	if (state->audio == NULL) {
		return;
	}
	uint64_t deadline = vlmx_now_ms() + 400;
	for (;;) {
		audio_tick(state->audio);
		struct vlmx_audio_snapshot snapshot;
		audio_snapshot(state->audio, &snapshot);
		bool have_data = snapshot.ready &&
			(snapshot.sink.present || snapshot.source.present ||
			 snapshot.stream_count > 0 ||
			 snapshot.source_stream_count > 0);
		audio_snapshot_free(&snapshot);
		if (have_data) {
			return;
		}
		uint64_t now = vlmx_now_ms();
		if (now >= deadline) {
			return;
		}
		int timeout = (int)(deadline - now);
		int audio_fd = audio_get_fd(state->audio);
		if (audio_fd >= 0) {
			struct pollfd pfd = {
				.fd = audio_fd,
				.events = POLLIN,
			};
			int ret = poll(&pfd, 1, timeout);
			if (ret > 0 && (pfd.revents & POLLIN)) {
				audio_handle_wakeup(state->audio);
			}
		} else {
			struct timespec ts = {
				.tv_sec = timeout / 1000,
				.tv_nsec = (timeout % 1000) * 1000000L,
			};
			nanosleep(&ts, NULL);
		}
	}
}

static sigset_t control_signal_mask(void) {
	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGINT);
	sigaddset(&mask, SIGTERM);
	sigaddset(&mask, SIGQUIT);
	sigaddset(&mask, SIGHUP);
	return mask;
}

static void block_control_signals(void) {
	sigset_t mask = control_signal_mask();
	if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0) {
		fprintf(stderr, "vlmx: sigprocmask: %s\n", strerror(errno));
	}
}

static int add_pollfd(struct pollfd *fds, int *nfds, int fd) {
	if (fd < 0) {
		return -1;
	}
	int idx = (*nfds)++;
	fds[idx] = (struct pollfd){
		.fd = fd,
		.events = POLLIN,
	};
	return idx;
}

static bool wait_for_device(struct vlmx_audio *audio,
		enum vlmx_row_kind kind, bool check_volume, int want_volume,
		bool check_mute, bool want_mute,
		struct vlmx_audio_device *out);

static int forward_command(const struct vlmx_command *command,
		const char *config_path,
		const struct vlmx_config_override *overrides, size_t count) {
	char line[128];
	(void)vlmx_command_format(command, line, sizeof(line));
	char reply[64] = {0};
	int ret = ipc_client_command_overrides(line, config_path, overrides,
		count, reply, sizeof(reply));
	if (ret != 0) {
		return ret;
	}
	if (strcmp(reply, "ok") == 0) {
		return 0;
	}
	return -3;
}

static int run_mixer(const char *config_path,
		const struct vlmx_config_override *overrides,
		size_t override_count, const struct vlmx_command *command) {
	// Block control signals before any library can start a thread (Pango,
	// fontconfig, PulseAudio) so every thread inherits the mask.
	block_control_signals();

	struct vlmx_state state;
	memset(&state, 0, sizeof(state));
	if (config_path != NULL) {
		state.config_path = strdup(config_path);
		if (state.config_path == NULL) {
			fprintf(stderr, "vlmx: out of memory\n");
			return 1;
		}
	}
	state.cli_overrides = overrides;
	state.cli_override_count = override_count;

	config_init_defaults(&state.config);
	char *default_path = NULL;
	const char *path = state.config_path;
	if (path == NULL) {
		default_path = config_default_path();
		path = default_path;
	}
	bool loaded = state.config_path != NULL ?
		config_load_file_required(&state.config, path) :
		config_load_file(&state.config, path);
	free(default_path);
	if (!loaded) {
		config_finish(&state.config);
		free(state.config_path);
		return 1;
	}
	if (!config_apply_overrides(&state.config, overrides,
			override_count)) {
		fprintf(stderr,
			"vlmx: failed to apply command-line configuration override\n");
		config_finish(&state.config);
		return 1;
	}

	state_init(&state);

	if (!ipc_init(&state)) {
		bool ok;
		if (command != NULL && command->action != VL_COMMAND_NONE) {
			int ret = forward_command(command, config_path,
				overrides, override_count);
			ok = ret == 0;
			if (ret == -1) {
				fprintf(stderr,
					"vlmx: failed to send command to running mixer\n");
			} else if (ret == -3) {
				fprintf(stderr, "vlmx: command failed\n");
			}
		} else {
			ok = ipc_client_command("toggle", NULL, 0) == 0;
		}
		state_finish(&state);
		return ok ? 0 : 1;
	}
	if (!wayland_init(&state)) {
		ipc_finish(&state);
		state_finish(&state);
		return 1;
	}
	// The mask was installed before any library threads were created, so
	// they inherit it and never receive these signals with default actions.
	sigset_t mask = control_signal_mask();
	state.signal_fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
	state.audio = audio_create();
	state.media = media_create();

	wait_for_initial_audio(&state);
	if (command != NULL && command->action != VL_COMMAND_NONE) {
		struct vlmx_audio_device device;
		if (!wait_for_device(state.audio, command->kind,
				false, 0, false, false, &device) ||
				!vlmx_command_apply(&state, command)) {
			if (state.signal_fd >= 0) {
				close(state.signal_fd);
				state.signal_fd = -1;
			}
			ipc_finish(&state);
			state_finish(&state);
			return 1;
		}
	}
	state_show(&state);

	while (state.running) {
		wl_display_dispatch_pending(state.display);
		if (wl_display_flush(state.display) < 0 && errno != EAGAIN) {
			break;
		}
		if (wl_display_prepare_read(state.display) != 0) {
			continue;
		}

		int timeout = -1;
		int state_timeout = state_next_timeout_ms(&state);
		if (state_timeout >= 0 &&
				(timeout < 0 || state_timeout < timeout)) {
			timeout = state_timeout;
		}
		int audio_timeout = audio_next_timeout_ms(state.audio);
		if (audio_timeout >= 0 &&
				(timeout < 0 || audio_timeout < timeout)) {
			timeout = audio_timeout;
		}

		struct pollfd fds[5];
		int nfds = 0;
		int signal_idx = add_pollfd(fds, &nfds, state.signal_fd);
		int wayland_idx = add_pollfd(fds, &nfds,
			wl_display_get_fd(state.display));
		int ipc_idx = add_pollfd(fds, &nfds, state.ipc_fd);
		int audio_idx = add_pollfd(fds, &nfds,
			audio_get_fd(state.audio));
		int media_idx = add_pollfd(fds, &nfds,
			media_get_fd(state.media));

		int ret = poll(fds, (nfds_t)nfds, timeout);
		if (ret < 0) {
			if (errno == EINTR) {
				wl_display_cancel_read(state.display);
				continue;
			}
			fprintf(stderr, "vlmx: poll: %s\n", strerror(errno));
			wl_display_cancel_read(state.display);
			break;
		}
		bool wayland_ready = wayland_idx >= 0 &&
			(fds[wayland_idx].revents & POLLIN);
		if (wayland_ready) {
			if (wl_display_read_events(state.display) < 0) {
				fprintf(stderr, "vlmx: Wayland connection lost\n");
				break;
			}
		} else {
			wl_display_cancel_read(state.display);
		}
		if (wayland_idx >= 0 &&
				(fds[wayland_idx].revents & (POLLERR | POLLHUP))) {
			break;
		}
		wl_display_dispatch_pending(state.display);
		if (wl_display_flush(state.display) < 0 && errno != EAGAIN &&
				errno != EPIPE) {
			break;
		}

		if (signal_idx >= 0 && (fds[signal_idx].revents & POLLIN)) {
			struct signalfd_siginfo info;
			while (read(state.signal_fd, &info, sizeof(info)) ==
					sizeof(info)) {
				if (info.ssi_signo == SIGHUP) {
					state_reload_config(&state);
				} else {
					state_request_exit(&state);
				}
			}
		}
		if (!state.running) {
			break;
		}
		if (ipc_idx >= 0 && (fds[ipc_idx].revents & POLLIN)) {
			ipc_handle_readable(&state);
		}
		if (!state.running) {
			break;
		}

		bool audio_woke = false;
		if (audio_idx >= 0 && (fds[audio_idx].revents & POLLIN)) {
			audio_handle_wakeup(state.audio);
			audio_woke = true;
		}
		audio_tick(state.audio);
		if (audio_woke) {
			bool changed = state_sync_rows(&state);
			if (changed && state.visible) {
				state_panel_content_changed(&state);
			}
		}
		if (media_idx >= 0 && (fds[media_idx].revents & POLLIN)) {
			media_handle_wakeup(state.media);
			if (state.visible &&
					state_media_controls_visible(&state)) {
				state_mark_panel_dirty(&state);
			}
		}
		state_tick(&state);
	}

	if (state.signal_fd >= 0) {
		close(state.signal_fd);
		state.signal_fd = -1;
	}
	ipc_finish(&state);
	state_finish(&state);
	return 0;
}

static void free_overrides(struct vlmx_config_override *overrides,
		size_t count) {
	for (size_t i = 0; i < count; i++) {
		free(overrides[i].name);
		free(overrides[i].value);
	}
	free(overrides);
}

static int append_override(struct vlmx_config_override **overrides,
		size_t *count, size_t *capacity, char *name, char *value) {
	if (*count == *capacity) {
		size_t new_capacity = *capacity == 0 ? 8 : *capacity * 2;
		struct vlmx_config_override *new_overrides = realloc(*overrides,
			new_capacity * sizeof(*new_overrides));
		if (new_overrides == NULL) {
			return -1;
		}
		*overrides = new_overrides;
		*capacity = new_capacity;
	}
	(*overrides)[*count].name = name;
	(*overrides)[*count].value = value;
	(*count)++;
	return 0;
}

// Returns 0 on success, 1 when help or version was printed, and -1 on error.
static int parse_options(int argc, char **argv,
		char **out_config_path,
		struct vlmx_config_override **out_overrides,
		size_t *out_count, char ***out_positions,
		int *out_position_count) {
	struct vlmx_config_override *overrides = NULL;
	char *config_path = NULL;
	size_t count = 0;
	size_t capacity = 0;
	struct vlmx_config validator;
	config_init_defaults(&validator);
	int status = -1;
	*out_config_path = NULL;
	*out_positions = NULL;
	*out_position_count = 0;
	char **positions = calloc((size_t)argc, sizeof(*positions));
	if (positions == NULL) {
		fprintf(stderr, "vlmx: out of memory\n");
		goto done;
	}
	int position_count = 0;

	for (int i = 1; i < argc; i++) {
		const char *arg = argv[i];
		if (arg[0] != '-' || arg[1] == '\0') {
			positions[position_count++] = argv[i];
			continue;
		}
		if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
			usage(stdout);
			status = 1;
			goto done;
		}
		if (strcmp(arg, "-v") == 0 || strcmp(arg, "--version") == 0) {
			printf("vlmx %s\n", VLMX_VERSION);
			status = 1;
			goto done;
		}
		if (arg[1] != '-' || arg[2] == '\0') {
			fprintf(stderr, "vlmx: unknown argument '%s'\n", arg);
			usage(stderr);
			goto done;
		}

		const char *name_start = arg + 2;
		const char *eq = strchr(name_start, '=');
		char *name = NULL;
		const char *value = NULL;
		if (eq != NULL) {
			name = strndup(name_start, (size_t)(eq - name_start));
			value = eq + 1;
		} else {
			if (i + 1 >= argc) {
				fprintf(stderr,
					"vlmx: option '--%s' requires a value\n",
					name_start);
				usage(stderr);
				goto done;
			}
			name = strdup(name_start);
			value = argv[++i];
		}
		if (name == NULL) {
			fprintf(stderr, "vlmx: out of memory\n");
			goto done;
		}
		if (strcmp(name, "config") == 0) {
			if (value[0] == '\0') {
				fprintf(stderr,
					"vlmx: option '--config' requires a path\n");
				usage(stderr);
				free(name);
				goto done;
			}
			char *expanded = config_expand_path(value);
			if (expanded == NULL) {
				fprintf(stderr, "vlmx: out of memory\n");
				free(name);
				goto done;
			}
			free(config_path);
			config_path = expanded;
			free(name);
			continue;
		}
		if (!config_apply_option(&validator, name, value)) {
			fprintf(stderr, "vlmx: invalid option '--%s=%s'\n",
				name, value);
			usage(stderr);
			free(name);
			goto done;
		}
		char *value_copy = strdup(value);
		if (value_copy == NULL ||
				append_override(&overrides, &count, &capacity,
					name, value_copy) < 0) {
			fprintf(stderr, "vlmx: out of memory\n");
			free(name);
			free(value_copy);
			goto done;
		}
	}
	*out_config_path = config_path;
	*out_overrides = overrides;
	*out_count = count;
	*out_positions = positions;
	*out_position_count = position_count;
	config_path = NULL;
	positions = NULL;
	status = 0;
done:
	config_finish(&validator);
	free(config_path);
	free(positions);
	if (status != 0) {
		free_overrides(overrides, count);
	}
	return status;
}

static bool parse_command_amount(const char *s, int *out) {
	errno = 0;
	char *end = NULL;
	long value = strtol(s, &end, 10);
	if (errno != 0 || end == s || *end != '\0' ||
			value < 1 || value > 10000) {
		return false;
	}
	*out = (int)value;
	return true;
}

static bool parse_command_tokens(char *const *tokens, int token_count,
		struct vlmx_command *out, const char **error) {
	memset(out, 0, sizeof(*out));
	if (token_count == 0) {
		return true;
	}
	int pos = 0;
	const char *target = tokens[pos++];
	if (strcmp(target, "sink") == 0) {
		out->kind = VL_ROW_SINK;
	} else if (strcmp(target, "source") == 0) {
		out->kind = VL_ROW_SOURCE;
	} else {
		*error = "unknown command";
		return false;
	}
	if (pos >= token_count) {
		*error = "missing command action";
		return false;
	}
	const char *action = tokens[pos++];
	if (strcmp(action, "up") == 0 || strcmp(action, "down") == 0) {
		out->action = strcmp(action, "up") == 0 ?
			VL_COMMAND_VOLUME_UP : VL_COMMAND_VOLUME_DOWN;
		if (pos < token_count) {
			if (!parse_command_amount(tokens[pos++], &out->amount)) {
				*error = "invalid volume amount";
				return false;
			}
		}
	} else if (strcmp(action, "mute") == 0) {
		if (pos >= token_count) {
			*error = "missing mute mode";
			return false;
		}
		const char *mode = tokens[pos++];
		if (strcmp(mode, "toggle") == 0) {
			out->action = VL_COMMAND_MUTE_TOGGLE;
		} else if (strcmp(mode, "on") == 0) {
			out->action = VL_COMMAND_MUTE_ON;
		} else if (strcmp(mode, "off") == 0) {
			out->action = VL_COMMAND_MUTE_OFF;
		} else {
			*error = "invalid mute mode";
			return false;
		}
	} else {
		*error = "unknown command action";
		return false;
	}
	if (pos != token_count) {
		*error = "unexpected command argument";
		return false;
	}
	return true;
}

static int parse_command(char *const *tokens, int token_count,
		struct vlmx_command *out) {
	const char *error = NULL;
	if (parse_command_tokens(tokens, token_count, out, &error)) {
		return 0;
	}
	fprintf(stderr, "vlmx: %s\n", error);
	usage(stderr);
	return -1;
}

static const char *command_kind_name(enum vlmx_row_kind kind) {
	return kind == VL_ROW_SINK ? "sink" : "source";
}

bool vlmx_command_format(const struct vlmx_command *command, char *out,
		size_t out_size) {
	if (command == NULL || out == NULL || out_size == 0 ||
			command->action == VL_COMMAND_NONE) {
		return false;
	}
	const char *kind = command_kind_name(command->kind);
	switch (command->action) {
	case VL_COMMAND_VOLUME_UP:
	case VL_COMMAND_VOLUME_DOWN:
		if (command->amount > 0) {
			snprintf(out, out_size, "%s %s %d", kind,
				command->action == VL_COMMAND_VOLUME_UP ?
				"up" : "down", command->amount);
		} else {
			snprintf(out, out_size, "%s %s", kind,
				command->action == VL_COMMAND_VOLUME_UP ?
				"up" : "down");
		}
		return true;
	case VL_COMMAND_MUTE_TOGGLE:
		snprintf(out, out_size, "%s mute toggle", kind);
		return true;
	case VL_COMMAND_MUTE_ON:
		snprintf(out, out_size, "%s mute on", kind);
		return true;
	case VL_COMMAND_MUTE_OFF:
		snprintf(out, out_size, "%s mute off", kind);
		return true;
	case VL_COMMAND_NONE:
		break;
	}
	return false;
}

bool vlmx_command_parse_line(const char *line, struct vlmx_command *out) {
	if (line == NULL || out == NULL) {
		return false;
	}
	char buffer[128];
	snprintf(buffer, sizeof(buffer), "%s", line);
	char *tokens[6];
	int count = 0;
	char *cursor = buffer;
	while (*cursor != '\0' && count < 6) {
		while (*cursor == ' ' || *cursor == '\t' ||
				*cursor == '\r' || *cursor == '\n') {
			cursor++;
		}
		if (*cursor == '\0') {
			break;
		}
		tokens[count++] = cursor;
		while (*cursor != '\0' && *cursor != ' ' &&
				*cursor != '\t' && *cursor != '\r' &&
				*cursor != '\n') {
			cursor++;
		}
		if (*cursor != '\0') {
			*cursor++ = '\0';
		}
	}
	if (count == 0) {
		return false;
	}
	const char *error = NULL;
	return parse_command_tokens(tokens, count, out, &error) &&
		out->action != VL_COMMAND_NONE;
}

static bool wait_for_device(struct vlmx_audio *audio,
		enum vlmx_row_kind kind, bool check_volume, int want_volume,
		bool check_mute, bool want_mute,
		struct vlmx_audio_device *out) {
	uint64_t deadline = vlmx_now_ms() + 3000;
	for (;;) {
		audio_tick(audio);
		struct vlmx_audio_snapshot snapshot;
		audio_snapshot(audio, &snapshot);
		bool matched = false;
		if (snapshot.ready) {
			struct vlmx_audio_device device =
				kind == VL_ROW_SINK ?
				snapshot.sink : snapshot.source;
			if (device.present &&
					(!check_volume ||
					 device.volume == want_volume) &&
					(!check_mute || device.mute == want_mute)) {
				*out = device;
				matched = true;
			}
		}
		audio_snapshot_free(&snapshot);
		if (matched) {
			return true;
		}
		uint64_t now = vlmx_now_ms();
		if (now >= deadline) {
			return false;
		}
		int wait = (int)(deadline - now);
		if (wait > 100) {
			wait = 100;
		}
		int fd = audio_get_fd(audio);
		if (fd >= 0) {
			struct pollfd pfd = {
				.fd = fd,
				.events = POLLIN,
			};
			if (poll(&pfd, 1, wait) > 0 &&
					(pfd.revents & POLLIN)) {
				audio_handle_wakeup(audio);
			}
		} else {
			struct timespec ts = {
				.tv_sec = wait / 1000,
				.tv_nsec = (wait % 1000) * 1000000L,
			};
			nanosleep(&ts, NULL);
		}
	}
}

int main(int argc, char **argv) {
	signal(SIGPIPE, SIG_IGN);
	char *config_path = NULL;
	struct vlmx_config_override *overrides = NULL;
	size_t override_count = 0;
	char **positions = NULL;
	int position_count = 0;
	int parse_status = parse_options(argc, argv, &config_path,
		&overrides, &override_count, &positions, &position_count);
	if (parse_status > 0) {
		free(config_path);
		free(positions);
		return 0;
	}
	if (parse_status < 0) {
		free(config_path);
		free(positions);
		return 2;
	}
	struct vlmx_command command;
	if (parse_command(positions, position_count, &command) < 0) {
		free(config_path);
		free(positions);
		free_overrides(overrides, override_count);
		return 2;
	}
	free(positions);
	if (command.action != VL_COMMAND_NONE) {
		int forwarded = forward_command(&command, config_path,
			overrides, override_count);
		if (forwarded == 0) {
			free(config_path);
			free_overrides(overrides, override_count);
			return 0;
		}
		if (forwarded != -2) {
			if (forwarded == -3) {
				fprintf(stderr, "vlmx: command failed\n");
			} else {
				fprintf(stderr,
					"vlmx: failed to send command to running mixer\n");
			}
			free(config_path);
			free_overrides(overrides, override_count);
			return 1;
		}
		int ret = run_mixer(config_path, overrides, override_count,
			&command);
		free(config_path);
		free_overrides(overrides, override_count);
		return ret;
	}

	char reply[64] = {0};
	int ret = ipc_client_command("toggle", reply, sizeof(reply));
	if (ret == 0) {
		free(config_path);
		free_overrides(overrides, override_count);
		return 0;
	}
	if (ret != -2) {
		fprintf(stderr, "vlmx: failed to close running mixer\n");
		free(config_path);
		free_overrides(overrides, override_count);
		return 1;
	}
	ret = run_mixer(config_path, overrides, override_count, NULL);
	free(config_path);
	free_overrides(overrides, override_count);
	return ret;
}
