#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/wait.h>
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
		"Usage: vlmx [COMMAND]\n"
		"\n"
		"Commands:\n"
		"  toggle          Toggle the mixer (default)\n"
		"  show            Show the mixer\n"
		"  hide            Hide the mixer\n"
		"  reload          Reload the configuration\n"
		"  status          Print whether the mixer is visible\n"
		"  quit            Quit the daemon\n"
		"  daemon          Run the daemon in the foreground\n"
		"\n"
		"Options:\n"
		"  -h, --help      Show this help\n"
		"  -v, --version   Show the version\n");
}

static int run_daemon(void) {
	struct vlmx_state state;
	memset(&state, 0, sizeof(state));

	config_init_defaults(&state.config);
	char *config_path = config_default_path();
	if (!config_load_file(&state.config, config_path)) {
		free(config_path);
		config_finish(&state.config);
		return 1;
	}
	free(config_path);

	state_init(&state);

	if (!ipc_init(&state)) {
		state_finish(&state);
		return 1;
	}
	if (!wayland_init(&state)) {
		ipc_finish(&state);
		state_finish(&state);
		return 1;
	}
	state.audio = audio_create();

	signal(SIGPIPE, SIG_IGN);
	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGINT);
	sigaddset(&mask, SIGTERM);
	sigaddset(&mask, SIGQUIT);
	sigaddset(&mask, SIGHUP);
	if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0) {
		fprintf(stderr, "vlmx: sigprocmask: %s\n", strerror(errno));
	}
	state.signal_fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);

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

		struct pollfd fds[4];
		int nfds = 0;
		int signal_idx = -1, wayland_idx = -1;
		int ipc_idx = -1, audio_idx = -1;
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
					state.running = false;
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

static bool executable_path(char *buffer, size_t size) {
	ssize_t len = readlink("/proc/self/exe", buffer, size - 1);
	if (len <= 0 || (size_t)len >= size) {
		return false;
	}
	buffer[len] = '\0';
	return true;
}

static bool spawn_daemon(void) {
	char exe[4096];
	if (!executable_path(exe, sizeof(exe))) {
		return false;
	}
	pid_t pid = fork();
	if (pid < 0) {
		return false;
	}
	if (pid == 0) {
		setsid();
		int null_fd = open("/dev/null", O_RDWR);
		if (null_fd >= 0) {
			dup2(null_fd, STDIN_FILENO);
			dup2(null_fd, STDOUT_FILENO);
			dup2(null_fd, STDERR_FILENO);
			if (null_fd > STDERR_FILENO) {
				close(null_fd);
			}
		}
		execl(exe, exe, "daemon", (char *)NULL);
		_exit(127);
	}
	return true;
}

static int send_command_with_autostart(const char *command, char *reply,
		size_t reply_size) {
	int ret = ipc_client_command(command, reply, reply_size);
	if (ret != -2) {
		return ret;
	}
	if (strcmp(command, "show") != 0 &&
			strcmp(command, "toggle") != 0) {
		return -2;
	}
	if (!spawn_daemon()) {
		return -1;
	}
	for (int i = 0; i < 100; i++) {
		usleep(20000);
		ret = ipc_client_command(command, reply, reply_size);
		if (ret == 0) {
			return 0;
		}
		if (ret != -2 && ret != -1) {
			return ret;
		}
	}
	return -1;
}

int main(int argc, char **argv) {
	signal(SIGPIPE, SIG_IGN);
	const char *command = "toggle";
	if (argc >= 2) {
		if (strcmp(argv[1], "-h") == 0 ||
				strcmp(argv[1], "--help") == 0 ||
				strcmp(argv[1], "help") == 0) {
			usage(stdout);
			return 0;
		}
		if (strcmp(argv[1], "-v") == 0 ||
				strcmp(argv[1], "--version") == 0 ||
				strcmp(argv[1], "version") == 0) {
			printf("vlmx %s\n", VLMX_VERSION);
			return 0;
		}
		if (strcmp(argv[1], "daemon") == 0 ||
				strcmp(argv[1], "--daemon") == 0) {
			return run_daemon();
		}
		command = argv[1];
	}
	if (strcmp(command, "toggle") != 0 &&
			strcmp(command, "show") != 0 &&
			strcmp(command, "hide") != 0 &&
			strcmp(command, "reload") != 0 &&
			strcmp(command, "quit") != 0 &&
			strcmp(command, "status") != 0) {
		fprintf(stderr, "vlmx: unknown command '%s'\n", command);
		usage(stderr);
		return 2;
	}

	char reply[512] = {0};
	int ret = send_command_with_autostart(command, reply, sizeof(reply));
	if (ret == -2) {
		if (strcmp(command, "hide") == 0 ||
				strcmp(command, "quit") == 0) {
			return 0;
		}
		if (strcmp(command, "status") == 0) {
			printf("not running\n");
			return 1;
		}
		fprintf(stderr, "vlmx: daemon is not running\n");
		return 1;
	}
	if (ret != 0) {
		fprintf(stderr, "vlmx: failed to talk to daemon\n");
		return 1;
	}
	if (strncmp(reply, "error", 5) == 0) {
		fprintf(stderr, "vlmx: %s\n", reply);
		return 1;
	}
	if (strcmp(command, "status") == 0) {
		printf("%s\n", reply);
	}
	return 0;
}
