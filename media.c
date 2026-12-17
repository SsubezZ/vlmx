#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <gio/gio.h>
#include <playerctl/playerctl.h>

#include "vlmx.h"

#define VLMX_MEDIA_POLL_MS 1000

struct vlmx_media_player {
	char *instance;
	char *name;
	char *identity;
	PlayerctlPlayer *player;
	bool playing;
	struct vlmx_media *media;
};

struct vlmx_media {
	GMainContext *context;
	GMainLoop *loop;
	GThread *thread;
	GPtrArray *players;
	GMutex lock;
	int wake_fd;
};

struct vlmx_media_command_request {
	struct vlmx_media *media;
	struct vlmx_media_target target;
	enum vlmx_media_command command;
};

static void media_player_free(gpointer data) {
	struct vlmx_media_player *entry = data;
	if (entry == NULL) {
		return;
	}
	if (entry->player != NULL) {
		g_signal_handlers_disconnect_by_data(entry->player, entry);
		g_object_unref(entry->player);
	}
	g_free(entry->instance);
	g_free(entry->name);
	g_free(entry->identity);
	g_free(entry);
}

static void media_notify(struct vlmx_media *media) {
	if (media == NULL || media->wake_fd < 0) {
		return;
	}
	uint64_t one = 1;
	ssize_t ret = write(media->wake_fd, &one, sizeof(one));
	(void)ret;
}

static bool media_player_playing(PlayerctlPlayer *player) {
	gint status = PLAYERCTL_PLAYBACK_STATUS_STOPPED;
	g_object_get(player, "playback-status", &status, NULL);
	return status == PLAYERCTL_PLAYBACK_STATUS_PLAYING;
}

static bool media_refresh_player_locked(struct vlmx_media_player *entry) {
	bool playing = media_player_playing(entry->player);
	if (entry->playing == playing) {
		return false;
	}
	entry->playing = playing;
	return true;
}

static void media_player_status_changed(GObject *object, GParamSpec *pspec,
		gpointer user_data) {
	(void)object;
	(void)pspec;
	struct vlmx_media_player *entry = user_data;
	g_mutex_lock(&entry->media->lock);
	bool changed = media_refresh_player_locked(entry);
	g_mutex_unlock(&entry->media->lock);
	if (changed) {
		media_notify(entry->media);
	}
}

static void media_normalize(const char *input, char *out, size_t out_size) {
	if (out_size == 0) {
		return;
	}
	size_t j = 0;
	for (const unsigned char *p = (const unsigned char *)input;
			p != NULL && *p != '\0' && j + 1 < out_size; p++) {
		if (isalnum(*p)) {
			out[j++] = (char)tolower(*p);
		}
	}
	out[j] = '\0';
}

static bool media_name_matches(const char *a, const char *b) {
	char na[VL_MAX_NAME];
	char nb[VL_MAX_NAME];
	media_normalize(a, na, sizeof(na));
	media_normalize(b, nb, sizeof(nb));
	if (strlen(na) < 2 || strlen(nb) < 2) {
		return false;
	}
	return strstr(na, nb) != NULL || strstr(nb, na) != NULL;
}

static char *media_query_identity(const char *instance) {
	GError *error = NULL;
	GDBusConnection *connection = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL,
		&error);
	if (connection == NULL) {
		if (error != NULL) {
			g_error_free(error);
		}
		return NULL;
	}
	char *bus_name = g_strdup_printf("org.mpris.MediaPlayer2.%s", instance);
	GVariant *reply = g_dbus_connection_call_sync(connection, bus_name,
		"/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties",
		"Get",
		g_variant_new("(ss)", "org.mpris.MediaPlayer2", "Identity"),
		G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 1000, NULL,
		&error);
	g_free(bus_name);
	g_object_unref(connection);
	if (reply == NULL) {
		if (error != NULL) {
			g_error_free(error);
		}
		return NULL;
	}
	GVariant *value = NULL;
	g_variant_get(reply, "(v)", &value);
	char *identity = g_strdup(g_variant_get_string(value, NULL));
	g_variant_unref(value);
	g_variant_unref(reply);
	return identity;
}

static bool media_target_has_identity(const struct vlmx_media_target *target) {
	if (target == NULL) {
		return false;
	}
	return target->app_name[0] != '\0' ||
		target->app_binary[0] != '\0' ||
		target->app_id[0] != '\0' ||
		target->media_name[0] != '\0';
}

static bool media_player_matches(const struct vlmx_media_player *entry,
		const struct vlmx_media_target *target) {
	if (target == NULL) {
		return false;
	}
	const char *targets[] = {
		target->app_name,
		target->app_binary,
		target->app_id,
		target->media_name,
	};
	const char *players[] = {entry->name, entry->instance, entry->identity};
	for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
		if (targets[i][0] == '\0') {
			continue;
		}
		for (size_t j = 0; j < sizeof(players) / sizeof(players[0]);
				j++) {
			if (players[j] != NULL && players[j][0] != '\0' &&
					media_name_matches(targets[i],
						players[j])) {
				return true;
			}
		}
	}
	return false;
}

static struct vlmx_media_player *media_select_player_locked(
		struct vlmx_media *media,
		const struct vlmx_media_target *target) {
	if (media->players == NULL || media->players->len == 0) {
		return NULL;
	}
	struct vlmx_media_player *match = NULL;
	struct vlmx_media_player *first = NULL;
	struct vlmx_media_player *playing = NULL;
	for (guint i = 0; i < media->players->len; i++) {
		struct vlmx_media_player *entry =
			g_ptr_array_index(media->players, i);
		if (first == NULL) {
			first = entry;
		}
		if (entry->playing && playing == NULL) {
			playing = entry;
		}
		if (target != NULL && media_player_matches(entry, target)) {
			if (entry->playing) {
				return entry;
			}
			if (match == NULL) {
				match = entry;
			}
		}
	}
	if (match != NULL) {
		return match;
	}
	if (media_target_has_identity(target)) {
		return NULL;
	}
	return playing != NULL ? playing : first;
}

static bool players_contains(const struct vlmx_media *media,
		const char *instance) {
	for (guint i = 0; i < media->players->len; i++) {
		const struct vlmx_media_player *entry =
			g_ptr_array_index(media->players, i);
		if (g_strcmp0(entry->instance, instance) == 0) {
			return true;
		}
	}
	return false;
}

static void media_poll_players(struct vlmx_media *media) {
	GError *error = NULL;
	GList *names = playerctl_list_players(&error);
	if (error != NULL) {
		g_error_free(error);
		if (names != NULL) {
			g_list_free_full(names,
				(GDestroyNotify)playerctl_player_name_free);
		}
		return;
	}
	bool changed = false;
	g_mutex_lock(&media->lock);
	for (guint i = media->players->len; i > 0; i--) {
		struct vlmx_media_player *entry =
			g_ptr_array_index(media->players, i - 1);
		bool found = false;
		for (GList *l = names; l != NULL; l = l->next) {
			PlayerctlPlayerName *name = l->data;
			if (g_strcmp0(name->instance, entry->instance) == 0) {
				found = true;
				break;
			}
		}
		if (!found) {
			g_ptr_array_remove_index(media->players, i - 1);
			changed = true;
		}
	}
	g_mutex_unlock(&media->lock);
	for (GList *l = names; l != NULL; l = l->next) {
		PlayerctlPlayerName *name = l->data;
		g_mutex_lock(&media->lock);
		bool exists = players_contains(media, name->instance);
		g_mutex_unlock(&media->lock);
		if (exists) {
			continue;
		}
		GError *player_error = NULL;
		PlayerctlPlayer *player =
			playerctl_player_new_from_name(name, &player_error);
		if (player == NULL) {
			if (player_error != NULL) {
				g_error_free(player_error);
			}
			continue;
		}
		struct vlmx_media_player *entry =
			g_new0(struct vlmx_media_player, 1);
		entry->instance = g_strdup(name->instance);
		gchar *player_name = NULL;
		g_object_get(player, "player-name", &player_name, NULL);
		entry->name = player_name != NULL ? player_name :
			g_strdup(name->instance);
		entry->identity = media_query_identity(name->instance);
		entry->player = player;
		entry->media = media;
		entry->playing = media_player_playing(player);
		g_signal_connect(player, "notify::playback-status",
			G_CALLBACK(media_player_status_changed), entry);
		g_mutex_lock(&media->lock);
		if (players_contains(media, name->instance)) {
			g_mutex_unlock(&media->lock);
			media_player_free(entry);
			continue;
		}
		g_ptr_array_add(media->players, entry);
		g_mutex_unlock(&media->lock);
		changed = true;
	}
	g_list_free_full(names, (GDestroyNotify)playerctl_player_name_free);
	g_mutex_lock(&media->lock);
	for (guint i = 0; i < media->players->len; i++) {
		struct vlmx_media_player *entry =
			g_ptr_array_index(media->players, i);
		if (media_refresh_player_locked(entry)) {
			changed = true;
		}
	}
	g_mutex_unlock(&media->lock);
	if (changed) {
		media_notify(media);
	}
}

static gboolean media_poll_timeout(gpointer data) {
	media_poll_players(data);
	return G_SOURCE_CONTINUE;
}

static gboolean media_run_command(gpointer data) {
	struct vlmx_media_command_request *request = data;
	struct vlmx_media *media = request->media;
	g_mutex_lock(&media->lock);
	struct vlmx_media_player *entry =
		media_select_player_locked(media, &request->target);
	g_mutex_unlock(&media->lock);
	if (entry == NULL) {
		return G_SOURCE_REMOVE;
	}
	GError *error = NULL;
	switch (request->command) {
	case VL_MEDIA_CMD_PREVIOUS:
		playerctl_player_previous(entry->player, &error);
		break;
	case VL_MEDIA_CMD_PLAY_PAUSE:
		playerctl_player_play_pause(entry->player, &error);
		break;
	case VL_MEDIA_CMD_NEXT:
		playerctl_player_next(entry->player, &error);
		break;
	}
	if (error != NULL) {
		g_error_free(error);
	}
	g_mutex_lock(&media->lock);
	bool changed = media_refresh_player_locked(entry);
	g_mutex_unlock(&media->lock);
	if (changed) {
		media_notify(media);
	}
	return G_SOURCE_REMOVE;
}

static gpointer media_thread_main(gpointer data) {
	struct vlmx_media *media = data;
	g_main_context_push_thread_default(media->context);
	media_poll_players(media);
	GSource *timer = g_timeout_source_new(VLMX_MEDIA_POLL_MS);
	g_source_set_callback(timer, media_poll_timeout, media, NULL);
	g_source_attach(timer, media->context);
	g_source_unref(timer);
	g_main_loop_run(media->loop);
	g_main_context_pop_thread_default(media->context);
	return NULL;
}

struct vlmx_media *media_create(void) {
	struct vlmx_media *media = calloc(1, sizeof(*media));
	if (media == NULL) {
		return NULL;
	}
	media->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	if (media->wake_fd < 0) {
		free(media);
		return NULL;
	}
	g_mutex_init(&media->lock);
	media->context = g_main_context_new();
	media->loop = g_main_loop_new(media->context, FALSE);
	media->players = g_ptr_array_new_with_free_func(media_player_free);
	if (media->context == NULL || media->loop == NULL ||
			media->players == NULL) {
		if (media->players != NULL) {
			g_ptr_array_free(media->players, TRUE);
		}
		if (media->loop != NULL) {
			g_main_loop_unref(media->loop);
		}
		if (media->context != NULL) {
			g_main_context_unref(media->context);
		}
		g_mutex_clear(&media->lock);
		close(media->wake_fd);
		free(media);
		return NULL;
	}
	media->thread = g_thread_try_new("vlmx-media", media_thread_main,
		media, NULL);
	if (media->thread == NULL) {
		g_ptr_array_free(media->players, TRUE);
		g_main_loop_unref(media->loop);
		g_main_context_unref(media->context);
		g_mutex_clear(&media->lock);
		close(media->wake_fd);
		free(media);
		return NULL;
	}
	return media;
}

void media_destroy(struct vlmx_media *media) {
	if (media == NULL) {
		return;
	}
	if (media->loop != NULL) {
		g_main_loop_quit(media->loop);
	}
	if (media->thread != NULL) {
		g_thread_join(media->thread);
		media->thread = NULL;
	}
	if (media->players != NULL) {
		g_ptr_array_free(media->players, TRUE);
	}
	if (media->loop != NULL) {
		g_main_loop_unref(media->loop);
	}
	if (media->context != NULL) {
		g_main_context_unref(media->context);
	}
	g_mutex_clear(&media->lock);
	if (media->wake_fd >= 0) {
		close(media->wake_fd);
	}
	free(media);
}

int media_get_fd(struct vlmx_media *media) {
	return media != NULL ? media->wake_fd : -1;
}

void media_handle_wakeup(struct vlmx_media *media) {
	if (media == NULL || media->wake_fd < 0) {
		return;
	}
	uint64_t value;
	while (read(media->wake_fd, &value, sizeof(value)) > 0) {
		// Drain all pending wakeups.
	}
}

bool media_target_status(struct vlmx_media *media,
		const struct vlmx_media_target *target, bool *has_player,
		bool *playing) {
	bool has = false;
	bool active = false;
	if (media != NULL) {
		g_mutex_lock(&media->lock);
		struct vlmx_media_player *entry =
			media_select_player_locked(media, target);
		if (entry != NULL) {
			has = true;
			active = entry->playing;
		}
		g_mutex_unlock(&media->lock);
	}
	if (has_player != NULL) {
		*has_player = has;
	}
	if (playing != NULL) {
		*playing = active;
	}
	return has;
}

void media_target_command(struct vlmx_media *media,
		const struct vlmx_media_target *target,
		enum vlmx_media_command command) {
	if (media == NULL || media->context == NULL || target == NULL) {
		return;
	}
	struct vlmx_media_command_request *request =
		g_new(struct vlmx_media_command_request, 1);
	if (request == NULL) {
		return;
	}
	request->media = media;
	request->target = *target;
	request->command = command;
	g_main_context_invoke_full(media->context, G_PRIORITY_DEFAULT,
		media_run_command, request, g_free);
}
