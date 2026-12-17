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
		"\n"
		"Show the volume mixer, or close the open mixer when run again.\n"
		"\n"
		"Options:\n"
		"  -h, --help        Show this help\n"
		"  -v, --version     Show the version\n"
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
	signal(SIGPIPE, SIG_IGN);
	sigset_t mask = control_signal_mask();
	if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0) {
		fprintf(stderr, "vlmx: sigprocmask: %s\n", strerror(errno));
	}
}

static int run_mixer(const struct vlmx_config_override *overrides,
		size_t override_count) {
	// Block control signals before any library can start a thread (Pango,
	// fontconfig, PulseAudio) so every thread inherits the mask.
	block_control_signals();

	struct vlmx_state state;
	memset(&state, 0, sizeof(state));
	state.cli_overrides = overrides;
	state.cli_override_count = override_count;

	config_init_defaults(&state.config);
	char *config_path = config_default_path();
	if (!config_load_file(&state.config, config_path)) {
		free(config_path);
		config_finish(&state.config);
		return 1;
	}
	free(config_path);
	if (!config_apply_overrides(&state.config, overrides,
			override_count)) {
		fprintf(stderr,
			"vlmx: failed to apply command-line configuration override\n");
		config_finish(&state.config);
		return 1;
	}

	state_init(&state);

	if (!ipc_init(&state)) {
		bool closed_existing =
			ipc_client_command("toggle", NULL, 0) == 0;
		state_finish(&state);
		return closed_existing ? 0 : 1;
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
		int signal_idx = -1, wayland_idx = -1;
		int ipc_idx = -1, audio_idx = -1, media_idx = -1;
		if (state.signal_fd >= 0) {
			signal_idx = nfds;
			fds[nfds++] = (struct pollfd){
				.fd = state.signal_fd,
				.events = POLLIN,
			};
		}
		wayland_idx = nfds;
		fds[nfds++] = (struct pollfd){
			.fd = wl_display_get_fd(state.display),
			.events = POLLIN,
		};
		if (state.ipc_fd >= 0) {
			ipc_idx = nfds;
			fds[nfds++] = (struct pollfd){
				.fd = state.ipc_fd,
				.events = POLLIN,
			};
		}
		int audio_fd = audio_get_fd(state.audio);
		if (audio_fd >= 0) {
			audio_idx = nfds;
			fds[nfds++] = (struct pollfd){
				.fd = audio_fd,
				.events = POLLIN,
			};
		}
		int media_fd = media_get_fd(state.media);
		if (media_fd >= 0) {
			media_idx = nfds;
			fds[nfds++] = (struct pollfd){
				.fd = media_fd,
				.events = POLLIN,
			};
		}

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
		struct vlmx_config_override **out_overrides,
		size_t *out_count) {
	struct vlmx_config_override *overrides = NULL;
	size_t count = 0;
	size_t capacity = 0;
	struct vlmx_config validator;
	config_init_defaults(&validator);

	for (int i = 1; i < argc; i++) {
		const char *arg = argv[i];
		if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
			usage(stdout);
			config_finish(&validator);
			free_overrides(overrides, count);
			return 1;
		}
		if (strcmp(arg, "-v") == 0 || strcmp(arg, "--version") == 0) {
			printf("vlmx %s\n", VLMX_VERSION);
			config_finish(&validator);
			free_overrides(overrides, count);
			return 1;
		}
		if (arg[0] != '-' || arg[1] != '-' || arg[2] == '\0') {
			fprintf(stderr, "vlmx: unknown argument '%s'\n", arg);
			usage(stderr);
			config_finish(&validator);
			free_overrides(overrides, count);
			return -1;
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
				config_finish(&validator);
				free_overrides(overrides, count);
				return -1;
			}
			name = strdup(name_start);
			value = argv[++i];
		}
		if (name == NULL) {
			fprintf(stderr, "vlmx: out of memory\n");
			config_finish(&validator);
			free_overrides(overrides, count);
			return -1;
		}
		if (!config_apply_option(&validator, name, value)) {
			fprintf(stderr, "vlmx: invalid option '--%s=%s'\n",
				name, value);
			usage(stderr);
			free(name);
			config_finish(&validator);
			free_overrides(overrides, count);
			return -1;
		}
		char *value_copy = strdup(value);
		if (value_copy == NULL ||
				append_override(&overrides, &count, &capacity,
					name, value_copy) < 0) {
			fprintf(stderr, "vlmx: out of memory\n");
			free(name);
			free(value_copy);
			config_finish(&validator);
			free_overrides(overrides, count);
			return -1;
		}
	}
	config_finish(&validator);
	*out_overrides = overrides;
	*out_count = count;
	return 0;
}

int main(int argc, char **argv) {
	signal(SIGPIPE, SIG_IGN);
	struct vlmx_config_override *overrides = NULL;
	size_t override_count = 0;
	int parse_status = parse_options(argc, argv, &overrides,
		&override_count);
	if (parse_status > 0) {
		return 0;
	}
	if (parse_status < 0) {
		return 2;
	}

	char reply[64] = {0};
	int ret = ipc_client_command("toggle", reply, sizeof(reply));
	if (ret == 0) {
		free_overrides(overrides, override_count);
		return 0;
	}
	if (ret != -2) {
		fprintf(stderr, "vlmx: failed to close running mixer\n");
		free_overrides(overrides, override_count);
		return 1;
	}
	ret = run_mixer(overrides, override_count);
	free_overrides(overrides, override_count);
	return ret;
}
