#include <errno.h>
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
	if (listen(fd, 128) < 0) {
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

static size_t read_line(int fd, char *buffer, size_t size) {
	size_t used = 0;
	if (size == 0) {
		return 0;
	}
	while (used < size - 1) {
		ssize_t r = read(fd, buffer + used, size - 1 - used);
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
	return used;
}

static bool uri_unreserved(unsigned char c) {
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
		(c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
		c == '~';
}

static char *percent_encode(const char *value) {
	static const char hex[] = "0123456789ABCDEF";
	size_t len = 0;
	for (const unsigned char *p = (const unsigned char *)value;
			*p != '\0'; p++) {
		len += uri_unreserved(*p) ? 1 : 3;
	}
	char *out = malloc(len + 1);
	if (out == NULL) {
		return NULL;
	}
	char *dst = out;
	for (const unsigned char *p = (const unsigned char *)value;
			*p != '\0'; p++) {
		if (uri_unreserved(*p)) {
			*dst++ = (char)*p;
		} else {
			*dst++ = '%';
			*dst++ = hex[*p >> 4];
			*dst++ = hex[*p & 0x0F];
		}
	}
	*dst = '\0';
	return out;
}

static int hex_digit(char c) {
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

static char *percent_decode(const char *value) {
	size_t len = strlen(value);
	char *out = malloc(len + 1);
	if (out == NULL) {
		return NULL;
	}
	char *dst = out;
	for (size_t i = 0; i < len; i++) {
		if (value[i] == '%') {
			if (i + 2 >= len) {
				free(out);
				return NULL;
			}
			int hi = hex_digit(value[i + 1]);
			int lo = hex_digit(value[i + 2]);
			if (hi < 0 || lo < 0) {
				free(out);
				return NULL;
			}
			*dst++ = (char)((hi << 4) | lo);
			i += 2;
		} else {
			*dst++ = value[i];
		}
	}
	*dst = '\0';
	return out;
}

static bool parse_vlmx2_request(char *line, struct vlmx_command *parsed,
		char **out_config_path,
		struct vlmx_config_override **out_overrides,
		size_t *out_override_count) {
	*out_config_path = NULL;
	*out_overrides = NULL;
	*out_override_count = 0;
	char *config_path = NULL;
	char *save = NULL;
	char *count_token = strtok_r(line, " \t\r\n", &save);
	if (count_token == NULL) {
		return false;
	}
	errno = 0;
	char *end = NULL;
	unsigned long override_count = strtoul(count_token, &end, 10);
	if (errno != 0 || end == count_token || *end != '\0' ||
			override_count > 128) {
		return false;
	}

	char **tokens = NULL;
	size_t token_count = 0;
	size_t token_capacity = 0;
	bool ok = false;
	for (;;) {
		char *token = strtok_r(NULL, " \t\r\n", &save);
		if (token == NULL) {
			break;
		}
		if (token_count == token_capacity) {
			size_t new_capacity = token_capacity == 0 ? 16 :
				token_capacity * 2;
			char **grown = realloc(tokens,
				new_capacity * sizeof(*grown));
			if (grown == NULL) {
				goto done;
			}
			tokens = grown;
			token_capacity = new_capacity;
		}
		tokens[token_count++] = token;
	}
	if (token_count < override_count) {
		goto done;
	}
	size_t command_token_count = token_count - override_count;
	if (command_token_count == 0) {
		goto done;
	}
	char command_line[512];
	size_t command_len = 0;
	for (size_t i = 0; i < command_token_count; i++) {
		if (i > 0) {
			if (command_len + 1 >= sizeof(command_line)) {
				goto done;
			}
			command_line[command_len++] = ' ';
		}
		size_t token_len = strlen(tokens[i]);
		if (command_len + token_len >= sizeof(command_line)) {
			goto done;
		}
		memcpy(command_line + command_len, tokens[i], token_len);
		command_len += token_len;
	}
	command_line[command_len] = '\0';
	if (!vlmx_command_parse_line(command_line, parsed)) {
		goto done;
	}

	struct vlmx_config_override *overrides = NULL;
	if (override_count > 0) {
		overrides = calloc(override_count, sizeof(*overrides));
		if (overrides == NULL) {
			goto done;
		}
	}
	size_t parsed_count = 0;
	for (size_t i = 0; i < override_count; i++) {
		char *token = tokens[command_token_count + i];
		char *eq = strchr(token, '=');
		if (eq == NULL || eq == token) {
			goto fail_overrides;
		}
		*eq = '\0';
		char *name = percent_decode(token);
		char *value = percent_decode(eq + 1);
		if (name == NULL || value == NULL) {
			free(name);
			free(value);
			goto fail_overrides;
		}
		if (strcmp(name, "@config") == 0) {
			if (value[0] == '\0') {
				free(name);
				free(value);
				goto fail_overrides;
			}
			free(config_path);
			config_path = value;
			free(name);
			continue;
		}
		overrides[parsed_count].name = name;
		overrides[parsed_count].value = value;
		parsed_count++;
	}
	*out_config_path = config_path;
	config_path = NULL;
	*out_overrides = overrides;
	*out_override_count = parsed_count;
	ok = true;
	goto done;

fail_overrides:
	if (overrides != NULL) {
		for (size_t i = 0; i < parsed_count; i++) {
			free(overrides[i].name);
			free(overrides[i].value);
		}
		free(overrides);
	}
	free(config_path);
done:
	free(tokens);
	return ok;
}

static void free_ipc_overrides(struct vlmx_config_override *overrides,
		size_t count) {
	if (overrides == NULL) {
		return;
	}
	for (size_t i = 0; i < count; i++) {
		free(overrides[i].name);
		free(overrides[i].value);
	}
	free(overrides);
}

static void handle_client(struct vlmx_state *state, int client_fd) {
	struct timeval timeout = {.tv_sec = 0, .tv_usec = 200000};
	setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout,
		sizeof(timeout));
	char buffer[16384];
	read_line(client_fd, buffer, sizeof(buffer));
	char *newline = strchr(buffer, '\n');
	if (newline != NULL) {
		*newline = '\0';
	}
	const char *reply = "error unknown command\n";
	if (strncmp(buffer, "VLMX2 ", 6) == 0) {
		struct vlmx_command parsed;
		char *config_path = NULL;
		struct vlmx_config_override *overrides = NULL;
		size_t override_count = 0;
		if (parse_vlmx2_request(buffer + 6, &parsed, &config_path,
				&overrides, &override_count)) {
			char *old_config_path = state->config_path;
			bool config_changed = false;
			if (config_path != NULL &&
					(old_config_path == NULL ||
					 strcmp(old_config_path, config_path) != 0)) {
				state->config_path = config_path;
				config_path = NULL;
				config_changed = true;
			}
			bool ok = state_apply_config_overrides(state,
				overrides, override_count);
			if (ok && config_changed && override_count == 0) {
				ok = state_reload_config(state);
			}
			if (!ok) {
				if (config_changed) {
					free(state->config_path);
					state->config_path = old_config_path;
				}
				reply = "error config\n";
			} else {
				if (config_changed) {
					free(old_config_path);
				}
				if (vlmx_command_apply(state, &parsed)) {
					state_timeout_reset(state);
					reply = "ok\n";
				} else {
					reply = "error failed\n";
				}
			}
			free(config_path);
			free_ipc_overrides(overrides, override_count);
		}
	} else {
		const char *command = trim_in_place(buffer);
		if (strcmp(command, "toggle") == 0 ||
				strcmp(command, "close") == 0) {
			state_request_exit(state);
			reply = "ok\n";
		} else {
			struct vlmx_command parsed;
			if (vlmx_command_parse_line(command, &parsed)) {
				if (vlmx_command_apply(state, &parsed)) {
					state_timeout_reset(state);
					reply = "ok\n";
				} else {
					reply = "error failed\n";
				}
			}
		}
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
			break;
		}
		handle_client(state, client_fd);
		if (!state->running) {
			break;
		}
	}
}

// Returns 0 on success, -2 if no instance is running, -1 on other errors.
int ipc_client_command_overrides(const char *command,
		const char *config_path,
		const struct vlmx_config_override *overrides, size_t count,
		char *reply, size_t reply_size) {
	int fd = connect_to_instance();
	if (fd < 0) {
		if (errno == ENOENT || errno == ECONNREFUSED) {
			return -2;
		}
		return -1;
	}
	struct timeval timeout = {.tv_sec = 5, .tv_usec = 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

	size_t line_capacity = strlen(command) + 64;
	char *line = malloc(line_capacity);
	if (line == NULL) {
		close(fd);
		return -1;
	}
	size_t line_len = 0;
	bool has_config = config_path != NULL && config_path[0] != '\0';
	if ((overrides != NULL && count > 0) || has_config) {
		size_t token_count = count + (has_config ? 1 : 0);
		line_len = (size_t)snprintf(line, line_capacity, "VLMX2 %zu %s",
			token_count, command);
		for (size_t i = 0; i < token_count; i++) {
			const char *raw_name;
			const char *raw_value;
			if (has_config && i == 0) {
				raw_name = "@config";
				raw_value = config_path;
			} else {
				size_t oi = i - (has_config ? 1 : 0);
				raw_name = overrides[oi].name;
				raw_value = overrides[oi].value;
			}
			char *name = percent_encode(raw_name);
			char *value = percent_encode(raw_value);
			if (name == NULL || value == NULL) {
				free(name);
				free(value);
				free(line);
				close(fd);
				return -1;
			}
			size_t needed = 1 + strlen(name) + 1 +
				strlen(value) + 2;
			if (line_len + needed > line_capacity) {
				size_t new_capacity = line_capacity;
				while (line_len + needed > new_capacity) {
					new_capacity *= 2;
				}
				char *grown = realloc(line, new_capacity);
				if (grown == NULL) {
					free(name);
					free(value);
					free(line);
					close(fd);
					return -1;
				}
				line = grown;
				line_capacity = new_capacity;
			}
			line[line_len++] = ' ';
			size_t name_len = strlen(name);
			memcpy(line + line_len, name, name_len);
			line_len += name_len;
			line[line_len++] = '=';
			size_t value_len = strlen(value);
			memcpy(line + line_len, value, value_len);
			line_len += value_len;
			free(name);
			free(value);
		}
	} else {
		size_t command_len = strlen(command);
		memcpy(line, command, command_len);
		line_len = command_len;
	}
	line[line_len++] = '\n';
	size_t total = line_len;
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
	size_t used = read_line(fd, buffer, sizeof(buffer));
	close(fd);
	if (used == 0) {
		return -1;
	}
	const char *text = trim_in_place(buffer);
	if (reply != NULL && reply_size > 0) {
		snprintf(reply, reply_size, "%s", text);
	}
	return 0;
}

int ipc_client_command(const char *command, char *reply, size_t reply_size) {
	return ipc_client_command_overrides(command, NULL, NULL, 0, reply,
		reply_size);
}
