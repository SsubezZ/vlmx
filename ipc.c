#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "vlmx.h"

const char *ipc_socket_path(void) {
	static char path[256];
	static bool initialized = false;
	if (!initialized) {
		const char *runtime_dir = getenv("XDG_RUNTIME_DIR");
		if (runtime_dir != NULL && runtime_dir[0] != '\0') {
			snprintf(path, sizeof(path), "%s/vlmx.sock", runtime_dir);
		} else {
			snprintf(path, sizeof(path), "/tmp/vlmx-%u.sock",
				(unsigned)getuid());
		}
		initialized = true;
	}
	return path;
}

static bool fill_address(struct sockaddr_un *addr) {
	memset(addr, 0, sizeof(*addr));
	addr->sun_family = AF_UNIX;
	const char *path = ipc_socket_path();
	if (strlen(path) >= sizeof(addr->sun_path)) {
		fprintf(stderr, "vlmx: socket path is too long: %s\n", path);
		return false;
	}
	snprintf(addr->sun_path, sizeof(addr->sun_path), "%s", path);
	return true;
}

static int connect_to_instance(void) {
	struct sockaddr_un addr;
	if (!fill_address(&addr)) {
		return -1;
	}
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		return -1;
	}
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		int saved_errno = errno;
		close(fd);
		errno = saved_errno;
		return -1;
	}
	return fd;
}

static bool probe_instance(void) {
	// An instance may have bound its socket but not called listen() yet;
	// give it a moment before treating the socket as stale.
	for (int i = 0; i < 10; i++) {
		int probe = connect_to_instance();
		if (probe >= 0) {
			close(probe);
			return true;
		}
		if (i < 9) {
			usleep(5000);
		}
	}
	return false;
}

bool ipc_init(struct vlmx_state *state) {
	struct sockaddr_un addr;
	if (!fill_address(&addr)) {
		return false;
	}
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		fprintf(stderr, "vlmx: socket: %s\n", strerror(errno));
		return false;
	}
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		if (errno == EADDRINUSE) {
			if (probe_instance()) {
				close(fd);
				return false;
			}
			unlink(ipc_socket_path());
			if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
				fprintf(stderr, "vlmx: bind %s: %s\n",
					ipc_socket_path(), strerror(errno));
				close(fd);
				return false;
			}
		} else {
			fprintf(stderr, "vlmx: bind %s: %s\n", ipc_socket_path(),
				strerror(errno));
			close(fd);
			return false;
		}
	}
	chmod(ipc_socket_path(), 0600);
	if (listen(fd, 16) < 0) {
		fprintf(stderr, "vlmx: listen: %s\n", strerror(errno));
		close(fd);
		unlink(ipc_socket_path());
		return false;
	}
	state->ipc_fd = fd;
	state->socket_path = strdup(ipc_socket_path());
	return true;
}

void ipc_finish(struct vlmx_state *state) {
	if (state->ipc_fd >= 0) {
		close(state->ipc_fd);
		state->ipc_fd = -1;
	}
	if (state->socket_path != NULL) {
		unlink(state->socket_path);
		free(state->socket_path);
		state->socket_path = NULL;
	}
}

static const char *trim_in_place(char *s) {
	while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
		s++;
	}
	char *end = s + strlen(s);
	while (end > s &&
			(end[-1] == ' ' || end[-1] == '\t' ||
			 end[-1] == '\r' || end[-1] == '\n')) {
		end--;
	}
	*end = '\0';
	return s;
}

static void handle_client(struct vlmx_state *state, int client_fd) {
	struct timeval timeout = {.tv_sec = 0, .tv_usec = 200000};
	setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout,
		sizeof(timeout));
	char buffer[512];
	size_t used = 0;
	while (used < sizeof(buffer) - 1) {
		ssize_t r = read(client_fd, buffer + used, sizeof(buffer) - 1 - used);
		if (r > 0) {
			used += (size_t)r;
			if (memchr(buffer, '\n', used) != NULL) {
				break;
			}
		} else if (r < 0 && errno == EINTR) {
			continue;
		} else {
			break;
		}
	}
	buffer[used] = '\0';
	char *newline = strchr(buffer, '\n');
	if (newline != NULL) {
		*newline = '\0';
	}
	const char *command = trim_in_place(buffer);
	const char *reply = "error unknown command\n";
	if (strcmp(command, "toggle") == 0 || strcmp(command, "close") == 0) {
		state_request_exit(state);
		reply = "ok\n";
	}
	ssize_t ignored = write(client_fd, reply, strlen(reply));
	(void)ignored;
	close(client_fd);
}

void ipc_handle_readable(struct vlmx_state *state) {
	if (state->ipc_fd < 0) {
		return;
	}
	for (;;) {
		int client_fd = accept(state->ipc_fd, NULL, NULL);
		if (client_fd < 0) {
			if (errno == EINTR) {
				continue;
			}
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				break;
			}
			break;
		}
		handle_client(state, client_fd);
		if (!state->running) {
			break;
		}
	}
}

// Returns 0 on success, -2 if no instance is running, -1 on other errors.
int ipc_client_command(const char *command, char *reply, size_t reply_size) {
	int fd = connect_to_instance();
	if (fd < 0) {
		if (errno == ENOENT || errno == ECONNREFUSED) {
			return -2;
		}
		return -1;
	}
	struct timeval timeout = {.tv_sec = 2, .tv_usec = 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
	size_t len = strlen(command);
	char *line = malloc(len + 2);
	if (line == NULL) {
		close(fd);
		return -1;
	}
	memcpy(line, command, len);
	line[len] = '\n';
	line[len + 1] = '\0';
	size_t total = len + 1;
	size_t sent = 0;
	while (sent < total) {
		ssize_t w = write(fd, line + sent, total - sent);
		if (w > 0) {
			sent += (size_t)w;
		} else if (w < 0 && errno == EINTR) {
			continue;
		} else {
			free(line);
			close(fd);
			return -1;
		}
	}
	free(line);

	char buffer[512];
	size_t used = 0;
	while (used < sizeof(buffer) - 1) {
		ssize_t r = read(fd, buffer + used, sizeof(buffer) - 1 - used);
		if (r > 0) {
			used += (size_t)r;
			if (memchr(buffer, '\n', used) != NULL) {
				break;
			}
		} else if (r < 0 && errno == EINTR) {
			continue;
		} else {
			break;
		}
	}
	close(fd);
	if (used == 0) {
		return -1;
	}
	buffer[used] = '\0';
	const char *text = trim_in_place(buffer);
	if (reply != NULL && reply_size > 0) {
		snprintf(reply, reply_size, "%s", text);
	}
	return 0;
}
