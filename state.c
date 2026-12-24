#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <linux/input-event-codes.h>

#include "vlmx.h"

static int clamp_int(int value, int min, int max) {
	if (value < min) {
		return min;
	}
	if (value > max) {
		return max;
	}
	return value;
}

void state_init(struct vlmx_state *state) {
	state->running = true;
	state->visible = false;
	wl_list_init(&state->outputs);
	wl_list_init(&state->seats);
	state->ipc_fd = -1;
	state->signal_fd = -1;
	state->media_hovered = vlmx_key_none();
	state->media_hovered_button = -1;
	state->media_pressed = vlmx_key_none();
	state->media_pressed_button = -1;
	state->next_group_id = 1;
	memset(state->held_streams, 0, sizeof(state->held_streams));

	state->scratch_surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		1, 1);
	state->scratch_cairo = cairo_create(state->scratch_surface);
	state->scratch_pango = pango_cairo_create_context(state->scratch_cairo);
	configure_text(state->scratch_cairo, state->scratch_pango);
	state->repeat_delay_ms = 400;
	state->repeat_rate_ms = 40;
	state->timeout_deadline_ms = 0;
}

void state_request_exit(struct vlmx_state *state) {
	state->running = false;
	state_repeat_stop(state);
}

void state_repeat_stop(struct vlmx_state *state) {
	state->pressed_key_valid = false;
	state->repeat_active = false;
}

void state_finish(struct vlmx_state *state) {
	state_hide(state);
	if (state->audio != NULL) {
		audio_destroy(state->audio);
		state->audio = NULL;
	}
	if (state->media != NULL) {
		media_destroy(state->media);
		state->media = NULL;
	}
	wayland_finish(state);
	free(state->rows);
	state->rows = NULL;
	state->row_count = 0;
	if (state->scratch_pango != NULL) {
		g_object_unref(state->scratch_pango);
	}
	if (state->scratch_cairo != NULL) {
		cairo_destroy(state->scratch_cairo);
	}
	if (state->scratch_surface != NULL) {
		cairo_surface_destroy(state->scratch_surface);
	}
	free(state->socket_path);
	free(state->config_path);
	state->config_path = NULL;
	free(state->group_ids);
	state->group_ids = NULL;
	state->group_id_count = 0;
	state->group_id_capacity = 0;
	free(state->last_streams);
	state->last_streams = NULL;
	state->last_stream_count = 0;
	state->last_stream_capacity = 0;
	for (size_t i = 0; i < state->dynamic_override_count; i++) {
		free(state->dynamic_overrides[i].name);
		free(state->dynamic_overrides[i].value);
	}
	free(state->dynamic_overrides);
	state->dynamic_overrides = NULL;
	state->dynamic_override_count = 0;
	state->dynamic_override_capacity = 0;
	config_finish(&state->config);
}

static bool key_belongs_to_drag(struct vlmx_state *state,
		struct vlmx_key key) {
	if (!state->dragging || !state->drag_key.valid) {
		return false;
	}
	if (vlmx_key_eq(key, state->drag_key)) {
		return true;
	}
	if (state->drag_key.kind != VL_ROW_STREAM_GROUP ||
			key.kind != VL_ROW_STREAM) {
		return false;
	}
	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_row *row = &state->rows[i];
		if (row->kind == VL_ROW_STREAM && row->index == key.index &&
				row->group_id == state->drag_key.index) {
			return true;
		}
	}
	return false;
}

static bool prune_overrides(struct vlmx_state *state, uint64_t now) {
	bool removed = false;
	for (size_t i = 0; i < VLMX_MAX_OVERRIDES; i++) {
		struct vlmx_override *ov = &state->overrides[i];
		if (!ov->key.valid) {
			continue;
		}
		bool active_drag = key_belongs_to_drag(state, ov->key);
		bool empty = !ov->has_volume && !ov->has_mute;
		if (empty) {
			memset(ov, 0, sizeof(*ov));
			removed = true;
		} else if (now >= ov->expires_ms) {
			if (active_drag) {
				ov->expires_ms = now + VLMX_OVERRIDE_TTL_MS;
				continue;
			}
			memset(ov, 0, sizeof(*ov));
			removed = true;
		}
	}
	return removed;
}

static struct vlmx_override *find_override(struct vlmx_state *state,
		struct vlmx_key key) {
	for (size_t i = 0; i < VLMX_MAX_OVERRIDES; i++) {
		if (state->overrides[i].key.valid &&
				vlmx_key_eq(state->overrides[i].key, key)) {
			return &state->overrides[i];
		}
	}
	return NULL;
}

static struct vlmx_override *get_override(struct vlmx_state *state,
		struct vlmx_key key, uint64_t now) {
	struct vlmx_override *ov = find_override(state, key);
	if (ov != NULL) {
		return ov;
	}
	for (size_t i = 0; i < VLMX_MAX_OVERRIDES; i++) {
		if (!state->overrides[i].key.valid) {
			ov = &state->overrides[i];
			memset(ov, 0, sizeof(*ov));
			ov->key = key;
			return ov;
		}
	}
	// Table is full of live overrides: replace the earliest expiring one.
	ov = &state->overrides[0];
	for (size_t i = 1; i < VLMX_MAX_OVERRIDES; i++) {
		if (state->overrides[i].expires_ms < ov->expires_ms) {
			ov = &state->overrides[i];
		}
	}
	memset(ov, 0, sizeof(*ov));
	ov->key = key;
	return ov;
}

static void override_set_volume(struct vlmx_state *state, struct vlmx_key key,
		int volume) {
	uint64_t now = vlmx_now_ms();
	prune_overrides(state, now);
	struct vlmx_override *ov = get_override(state, key, now);
	ov->has_volume = true;
	ov->volume = volume;
	ov->expires_ms = now + VLMX_OVERRIDE_TTL_MS;
}

static void override_set_mute(struct vlmx_state *state, struct vlmx_key key,
		bool mute) {
	uint64_t now = vlmx_now_ms();
	prune_overrides(state, now);
	struct vlmx_override *ov = get_override(state, key, now);
	ov->has_mute = true;
	ov->mute = mute;
	ov->expires_ms = now + VLMX_OVERRIDE_TTL_MS;
}

static void apply_overrides(struct vlmx_state *state, struct vlmx_row *row) {
	struct vlmx_key key = vlmx_row_key(row);
	struct vlmx_override *ov = find_override(state, key);
	if (ov == NULL) {
		return;
	}
	if (ov->has_volume) {
		if (row->volume == ov->volume) {
			ov->has_volume = false;
		} else {
			row->volume = ov->volume;
		}
	}
	if (ov->has_mute) {
		if (row->mute == ov->mute) {
			ov->has_mute = false;
		} else {
			row->mute = ov->mute;
		}
	}
}

static void append_row(struct vlmx_state *state, struct vlmx_row **rows,
		size_t *count, size_t *capacity, struct vlmx_row row) {
	if (*count == *capacity) {
		size_t new_cap = *capacity == 0 ? 16 : *capacity * 2;
		struct vlmx_row *new_rows = realloc(*rows,
			new_cap * sizeof(*new_rows));
		if (new_rows == NULL) {
			return;
		}
		*rows = new_rows;
		*capacity = new_cap;
	}
	apply_overrides(state, &row);
	(*rows)[(*count)++] = row;
}

static int stream_index_cmp(const void *a, const void *b) {
	const struct vlmx_audio_stream *sa = a;
	const struct vlmx_audio_stream *sb = b;
	if (sa->index < sb->index) {
		return -1;
	}
	if (sa->index > sb->index) {
		return 1;
	}
	return 0;
}

static bool rows_equal(const struct vlmx_row *a, size_t a_count,
		const struct vlmx_row *b, size_t b_count) {
	if (a_count != b_count) {
		return false;
	}
	for (size_t i = 0; i < a_count; i++) {
		if (a[i].kind != b[i].kind || a[i].index != b[i].index ||
				a[i].group_id != b[i].group_id ||
				a[i].container_id != b[i].container_id ||
				a[i].child_count != b[i].child_count ||
				a[i].media_controls != b[i].media_controls ||
				a[i].held != b[i].held ||
				a[i].volume != b[i].volume || a[i].mute != b[i].mute ||
				strcmp(a[i].label, b[i].label) != 0 ||
				memcmp(&a[i].media_target, &b[i].media_target,
					sizeof(a[i].media_target)) != 0) {
			return false;
		}
	}
	return true;
}

static bool key_exists(const struct vlmx_row *rows, size_t count,
		struct vlmx_key key) {
	if (!key.valid) {
		return false;
	}
	for (size_t i = 0; i < count; i++) {
		if (rows[i].kind == key.kind && rows[i].index == key.index) {
			return true;
		}
	}
	return false;
}

static void copy_label(char *out, size_t out_size, const char *src) {
	if (out_size == 0) {
		return;
	}
	size_t len = strlen(src);
	if (len >= out_size) {
		len = out_size - 1;
	}
	memcpy(out, src, len);
	out[len] = '\0';
}

static void stream_row_label(const struct vlmx_audio_stream *streams,
		size_t count, size_t idx, char *out, size_t out_size) {
	if (out_size == 0) {
		return;
	}
	const char *base = streams[idx].label;
	size_t total = 0;
	size_t ordinal = 0;
	for (size_t j = 0; j < count; j++) {
		if (strcmp(streams[j].label, base) == 0) {
			total++;
			if (j <= idx) {
				ordinal++;
			}
		}
	}
	if (total <= 1) {
		copy_label(out, out_size, base);
		return;
	}
	char suffix[32];
	int suffix_len = snprintf(suffix, sizeof(suffix), " (%zu)", ordinal);
	if (suffix_len < 0) {
		copy_label(out, out_size, base);
		return;
	}
	size_t suffix_size = (size_t)suffix_len;
	if (suffix_size >= out_size) {
		suffix_size = out_size - 1;
	}
	size_t base_len = strlen(base);
	size_t avail = out_size - 1 - suffix_size;
	if (base_len > avail) {
		base_len = avail;
	}
	memcpy(out, base, base_len);
	memcpy(out + base_len, suffix, suffix_size);
	out[base_len + suffix_size] = '\0';
}

static const char *stream_app_label(const struct vlmx_audio_stream *stream) {
	if (stream->media_target.app_name[0] != '\0') {
		return stream->media_target.app_name;
	}
	if (stream->media_target.app_binary[0] != '\0') {
		return stream->media_target.app_binary;
	}
	if (stream->media_target.app_id[0] != '\0') {
		return stream->media_target.app_id;
	}
	return "Streams";
}

// Keyed by application identity only: tab/media names change when a browser
// recreates a stream, and a changed name must still match the held row
// instead of briefly showing both and expanding the group.
static void stream_identity(const struct vlmx_audio_stream *stream,
		char *out, size_t out_size) {
	char app[VL_MAX_NAME];
	char binary[VL_MAX_NAME];
	char id[VL_MAX_NAME];
	vlmx_normalize_identity(stream->media_target.app_name, app, sizeof(app));
	vlmx_normalize_identity(stream->media_target.app_binary, binary,
		sizeof(binary));
	vlmx_normalize_identity(stream->media_target.app_id, id, sizeof(id));
	if (app[0] == '\0' && binary[0] == '\0' && id[0] == '\0') {
		const char sep[] = " \xE2\x80\x94 ";
		const char *pos = strstr(stream->label, sep);
		if (pos != NULL) {
			char prefix[VL_MAX_LABEL];
			size_t len = (size_t)(pos - stream->label);
			if (len >= sizeof(prefix)) {
				len = sizeof(prefix) - 1;
			}
			memcpy(prefix, stream->label, len);
			prefix[len] = '\0';
			vlmx_normalize_identity(prefix, app, sizeof(app));
		}
	}
	if (app[0] == '\0' && binary[0] == '\0' && id[0] == '\0') {
		snprintf(out, out_size, "stream:%u", stream->index);
		return;
	}
	snprintf(out, out_size, "%s|%s|%s", app, binary, id);
}

static uint32_t stream_group_id(struct vlmx_state *state,
		const char *identity) {
	for (size_t i = 0; i < state->group_id_count; i++) {
		if (strcmp(state->group_ids[i].identity, identity) == 0) {
			return state->group_ids[i].id;
		}
	}
	if (state->group_id_count == state->group_id_capacity) {
		size_t new_cap = state->group_id_capacity == 0 ?
			8 : state->group_id_capacity * 2;
		struct vlmx_group_id *new_ids = realloc(state->group_ids,
			new_cap * sizeof(*new_ids));
		if (new_ids == NULL) {
			return 0;
		}
		state->group_ids = new_ids;
		state->group_id_capacity = new_cap;
	}
	struct vlmx_group_id *entry =
		&state->group_ids[state->group_id_count++];
	snprintf(entry->identity, sizeof(entry->identity), "%s", identity);
	entry->id = state->next_group_id++;
	return entry->id;
}

static void strip_app_prefix(char *label) {
	const char sep[] = " \xE2\x80\x94 ";
	char *pos = strstr(label, sep);
	if (pos == NULL) {
		return;
	}
	char *rest = pos + strlen(sep);
	if (rest[0] == '\0') {
		return;
	}
	memmove(label, rest, strlen(rest) + 1);
}

// Browsers reset a stream's media name to the generic "AudioStream" or to
// the active tab's title (duplicating a sibling) when a stream is paused or
// recreated. Keep the last real label in those transient states so grouped
// rows don't lose their long label (and resize the panel) across pause/resume.
static bool stream_label_is_generic(const char *label) {
	const char sep[] = " \xE2\x80\x94 ";
	const char *media = strstr(label, sep);
	media = media != NULL ? media + strlen(sep) : label;
	return strcmp(media, "AudioStream") == 0;
}

static bool stream_index_present(const struct vlmx_audio_stream *streams,
		size_t count, uint32_t index) {
	for (size_t i = 0; i < count; i++) {
		if (streams[i].index == index) {
			return true;
		}
	}
	return false;
}

static const char *previous_stream_label(const struct vlmx_state *state,
		const struct vlmx_audio_stream *stream, const char *key,
		const struct vlmx_audio_stream *live, size_t live_count,
		bool *used_held) {
	for (size_t i = 0; i < state->last_stream_count; i++) {
		const struct vlmx_audio_stream *last = &state->last_streams[i];
		if (last->index != stream->index ||
				stream_label_is_generic(last->label)) {
			continue;
		}
		char last_key[VL_MAX_NAME * 3];
		stream_identity(last, last_key, sizeof(last_key));
		if (strcmp(last_key, key) == 0) {
			return last->label;
		}
	}
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < VLMX_MAX_OVERRIDES; i++) {
			const struct vlmx_held_stream *held =
				&state->held_streams[i];
			if (!held->valid || used_held[i] ||
					stream_label_is_generic(held->label) ||
					strcmp(held->key, key) != 0 ||
					(held->index != stream->index &&
					stream_index_present(live, live_count,
						held->index))) {
				continue;
			}
			if (pass == 0 && held->index != stream->index) {
				continue;
			}
			used_held[i] = true;
			return held->label;
		}
	}
	return NULL;
}

static bool stream_label_is_duplicate(const struct vlmx_audio_stream *streams,
		size_t count, size_t idx) {
	for (size_t j = 0; j < count; j++) {
		if (j != idx &&
				strcmp(streams[j].label, streams[idx].label) == 0) {
			return true;
		}
	}
	return false;
}

static void stabilize_stream_labels(struct vlmx_state *state,
		struct vlmx_audio_stream *streams, size_t count) {
	bool *duplicate = NULL;
	if (count > 0) {
		duplicate = calloc(count, sizeof(*duplicate));
	}
	if (duplicate != NULL) {
		for (size_t i = 0; i < count; i++) {
			duplicate[i] = stream_label_is_duplicate(streams,
				count, i);
		}
	}
	bool used_held[VLMX_MAX_OVERRIDES] = {false};
	for (size_t i = 0; i < count; i++) {
		bool generic = stream_label_is_generic(streams[i].label);
		bool duplicate_label = duplicate != NULL && duplicate[i];
		if (!generic && !duplicate_label && !streams[i].corked) {
			continue;
		}
		char key[VL_MAX_NAME * 3];
		stream_identity(&streams[i], key, sizeof(key));
		const char *previous = previous_stream_label(state,
			&streams[i], key, streams, count, used_held);
		if (previous != NULL) {
			copy_label(streams[i].label, sizeof(streams[i].label),
				previous);
		}
	}
	free(duplicate);
}

static struct vlmx_held_stream *slot_for_held_stream(
		struct vlmx_state *state) {
	for (int i = 0; i < VLMX_MAX_OVERRIDES; i++) {
		if (!state->held_streams[i].valid) {
			return &state->held_streams[i];
		}
	}
	struct vlmx_held_stream *oldest = &state->held_streams[0];
	for (int i = 1; i < VLMX_MAX_OVERRIDES; i++) {
		if (state->held_streams[i].expires_ms < oldest->expires_ms) {
			oldest = &state->held_streams[i];
		}
	}
	return oldest;
}

static void hold_stream(struct vlmx_state *state,
		const struct vlmx_audio_stream *stream, const char *key,
		uint64_t expires_ms) {
	struct vlmx_held_stream *held = NULL;
	for (int i = 0; i < VLMX_MAX_OVERRIDES; i++) {
		struct vlmx_held_stream *candidate = &state->held_streams[i];
		if (candidate->valid && candidate->index == stream->index &&
				strcmp(candidate->key, key) == 0) {
			held = candidate;
			break;
		}
	}
	if (held == NULL) {
		held = slot_for_held_stream(state);
		memset(held, 0, sizeof(*held));
		snprintf(held->key, sizeof(held->key), "%s", key);
		held->valid = true;
	}
	held->index = stream->index;
	held->volume = stream->volume;
	held->mute = stream->mute;
	held->media_target = stream->media_target;
	snprintf(held->label, sizeof(held->label), "%s", stream->label);
	held->expires_ms = expires_ms;
}

// Mimic swaync's MPRIS widget: keep a row alive while its player exists.
static bool held_player_alive(struct vlmx_state *state,
		const struct vlmx_held_stream *held) {
	if (state->media == NULL ||
			!vlmx_media_target_has_identity(&held->media_target)) {
		return false;
	}
	bool has_player = false;
	media_target_status(state->media, &held->media_target,
		&has_player, NULL);
	return has_player;
}

static bool prune_held_streams(struct vlmx_state *state, uint64_t now) {
	bool removed = false;
	for (int i = 0; i < VLMX_MAX_OVERRIDES; i++) {
		struct vlmx_held_stream *held = &state->held_streams[i];
		if (!held->valid || now < held->expires_ms) {
			continue;
		}
		if (state->config.stream_hold_ms > 0 &&
				held_player_alive(state, held)) {
			held->expires_ms = now +
				(uint64_t)state->config.stream_hold_ms;
			continue;
		}
		memset(held, 0, sizeof(*held));
		removed = true;
	}
	return removed;
}

static void remap_key_index(struct vlmx_state *state, uint32_t old_index,
		uint32_t new_index) {
	struct vlmx_key *keys[] = {&state->selected, &state->hovered,
		&state->drag_key, &state->press_mute_key,
		&state->media_hovered, &state->media_pressed};
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (keys[i]->valid && keys[i]->kind == VL_ROW_STREAM &&
				keys[i]->index == old_index) {
			keys[i]->index = new_index;
		}
	}
}

static void remember_streams(struct vlmx_state *state,
		const struct vlmx_audio_stream *streams, size_t count) {
	if (count > SIZE_MAX / sizeof(*state->last_streams)) {
		return;
	}
	if (count > state->last_stream_capacity) {
		struct vlmx_audio_stream *grown = realloc(state->last_streams,
			count * sizeof(*grown));
		if (grown == NULL) {
			return;
		}
		state->last_streams = grown;
		state->last_stream_capacity = count;
	}
	if (count > 0) {
		memcpy(state->last_streams, streams,
			count * sizeof(*state->last_streams));
	}
	state->last_stream_count = count;
}

static void effective_stream_values(struct vlmx_state *state,
		const struct vlmx_audio_stream *stream, int *volume,
		bool *mute) {
	*volume = stream->volume;
	*mute = stream->mute;
	struct vlmx_key key = {.kind = VL_ROW_STREAM, .index = stream->index,
		.valid = true};
	struct vlmx_override *ov = find_override(state, key);
	if (ov == NULL) {
		return;
	}
	if (ov->has_volume) {
		*volume = ov->volume;
	}
	if (ov->has_mute) {
		*mute = ov->mute;
	}
}

static struct vlmx_row make_stream_row(
		const struct vlmx_audio_snapshot *snapshot, size_t idx,
		uint32_t group_id, bool grouped) {
	struct vlmx_row row = {
		.kind = VL_ROW_STREAM,
		.index = snapshot->streams[idx].index,
		.group_id = grouped ? group_id : 0,
		.media_controls = !grouped,
		.media_target = snapshot->streams[idx].media_target,
		.volume = snapshot->streams[idx].volume,
		.mute = snapshot->streams[idx].mute,
		.held = snapshot->streams[idx].held,
	};
	stream_row_label(snapshot->streams, snapshot->stream_count, idx,
		row.label, sizeof(row.label));
	if (grouped) {
		strip_app_prefix(row.label);
	}
	return row;
}

static void append_flat_stream_rows(struct vlmx_state *state,
		const struct vlmx_audio_snapshot *snapshot,
		struct vlmx_row **rows, size_t *count, size_t *capacity) {
	for (size_t i = 0; i < snapshot->stream_count; i++) {
		struct vlmx_row row = make_stream_row(snapshot, i, 0, false);
		append_row(state, rows, count, capacity, row);
	}
}

struct stream_group {
	char identity[VL_MAX_NAME * 2];
	size_t first;
	size_t count;
};

static void append_stream_rows(struct vlmx_state *state,
		const struct vlmx_audio_snapshot *snapshot,
		struct vlmx_row **rows, size_t *count, size_t *capacity) {
	if (!state->config.show_streams) {
		return;
	}
	if (!state->config.group_streams || snapshot->stream_count == 0) {
		append_flat_stream_rows(state, snapshot, rows, count,
			capacity);
		return;
	}
	struct stream_group *groups = calloc(snapshot->stream_count,
		sizeof(*groups));
	if (groups == NULL) {
		append_flat_stream_rows(state, snapshot, rows, count,
			capacity);
		return;
	}
	size_t group_count = 0;
	for (size_t i = 0; i < snapshot->stream_count; i++) {
		char identity[VL_MAX_NAME * 2];
		stream_identity(&snapshot->streams[i], identity,
			sizeof(identity));
		size_t g = 0;
		for (; g < group_count; g++) {
			if (strcmp(groups[g].identity, identity) == 0) {
				break;
			}
		}
		if (g == group_count) {
			snprintf(groups[g].identity, sizeof(groups[g].identity),
				"%s", identity);
			groups[g].first = i;
			groups[g].count = 0;
			group_count++;
		}
		groups[g].count++;
	}
	for (size_t g = 0; g < group_count; g++) {
		bool grouped = groups[g].count > 1;
		uint32_t group_id = grouped ?
			stream_group_id(state, groups[g].identity) : 0;
		if (grouped && group_id == 0) {
			grouped = false;
		}
		if (grouped) {
			int max_volume = 0;
			bool all_muted = true;
			for (size_t i = 0; i < snapshot->stream_count; i++) {
				char identity[VL_MAX_NAME * 2];
				stream_identity(&snapshot->streams[i], identity,
					sizeof(identity));
				if (strcmp(identity, groups[g].identity) != 0) {
					continue;
				}
				int volume;
				bool mute;
				effective_stream_values(state,
					&snapshot->streams[i], &volume, &mute);
				if (volume > max_volume) {
					max_volume = volume;
				}
				if (!mute) {
					all_muted = false;
				}
			}
			const struct vlmx_audio_stream *first =
				&snapshot->streams[groups[g].first];
			struct vlmx_row parent = {
				.kind = VL_ROW_STREAM_GROUP,
				.index = group_id,
				.group_id = group_id,
				.child_count = groups[g].count,
				.media_controls = true,
				.media_target = first->media_target,
				.volume = max_volume,
				.mute = all_muted,
			};
			copy_label(parent.label, sizeof(parent.label),
				stream_app_label(first));
			append_row(state, rows, count, capacity, parent);
		}
		for (size_t i = 0; i < snapshot->stream_count; i++) {
			char identity[VL_MAX_NAME * 2];
			stream_identity(&snapshot->streams[i], identity,
				sizeof(identity));
			if (strcmp(identity, groups[g].identity) != 0) {
				continue;
			}
			struct vlmx_row row = make_stream_row(snapshot, i,
				group_id, grouped);
			append_row(state, rows, count, capacity, row);
		}
	}
	free(groups);
}

static void validate_key(struct vlmx_key *key, const struct vlmx_row *rows,
		size_t count) {
	if (key->valid && !key_exists(rows, count, *key)) {
		*key = vlmx_key_none();
	}
}

static bool prefer_initial_selection(struct vlmx_state *state) {
	if (state->selection_touched) {
		return false;
	}
	struct vlmx_key sink = vlmx_key_none();
	struct vlmx_key first = vlmx_key_none();
	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_row *row = &state->rows[i];
		if (row->kind == VL_ROW_MESSAGE) {
			continue;
		}
		struct vlmx_key key = vlmx_row_key(row);
		if (row->kind == VL_ROW_SINK && !sink.valid) {
			sink = key;
		}
		if (!first.valid) {
			first = key;
		}
	}
	struct vlmx_key chosen = sink.valid ? sink : first;
	if (!chosen.valid) {
		return false;
	}
	bool changed = false;
	bool hover_was_selection = !state->hovered.valid ||
		vlmx_key_eq(state->hovered, state->selected);
	if (!vlmx_key_eq(state->selected, chosen)) {
		state->selected = chosen;
		changed = true;
	}
	if (hover_was_selection) {
		state->hovered = chosen;
	}
	return changed;
}

bool state_sync_rows(struct vlmx_state *state) {
	struct vlmx_audio_snapshot snapshot;
	audio_snapshot(state->audio, &snapshot);
	if (snapshot.stream_count > 1) {
		qsort(snapshot.streams, snapshot.stream_count,
			sizeof(*snapshot.streams), stream_index_cmp);
	}
	if (snapshot.source_stream_count > 1) {
		qsort(snapshot.source_streams, snapshot.source_stream_count,
			sizeof(*snapshot.source_streams), stream_index_cmp);
	}

	uint64_t now = vlmx_now_ms();
	prune_overrides(state, now);
	prune_held_streams(state, now);
	if (state->config.stream_hold_ms == 0) {
		memset(state->held_streams, 0, sizeof(state->held_streams));
	}

	uint64_t hold_expires = now + (uint64_t)state->config.stream_hold_ms;

	for (int i = 0; i < VLMX_MAX_OVERRIDES; i++) {
		state->held_streams[i].matched = false;
	}

	// Detect streams that vanished since the last snapshot so they can be
	// kept as placeholders across a transient pause/resume. A stream is
	// considered gone when its PulseAudio index is no longer in the
	// snapshot; this works even when several tabs share an app/media
	// identity.
	if (state->config.stream_hold_ms > 0) {
		for (size_t i = 0; i < state->last_stream_count; i++) {
			const struct vlmx_audio_stream *prev =
				&state->last_streams[i];
			if (stream_index_present(snapshot.streams,
					snapshot.stream_count, prev->index)) {
				continue;
			}
			char key[VL_MAX_NAME * 3];
			stream_identity(prev, key, sizeof(key));
			hold_stream(state, prev, key, hold_expires);
		}
		// Do this after creating holds for vanished streams so a stream
		// recreated in the same update (new index, transient media name)
		// can still recover its previous label.
		stabilize_stream_labels(state, snapshot.streams,
			snapshot.stream_count);
	}

	// Build the effective stream list: live streams plus placeholders
	// for held streams that are not currently present. Grouping uses
	// this list, so a transient disappearance does not churn the parent
	// row or resize the panel.
	struct vlmx_audio_stream *effective = NULL;
	size_t effective_count = 0;
	size_t effective_cap = snapshot.stream_count + VLMX_MAX_OVERRIDES;
	if (state->config.stream_hold_ms > 0) {
		effective = calloc(effective_cap, sizeof(*effective));
	}
	if (effective != NULL) {
		for (size_t i = 0; i < snapshot.stream_count; i++) {
			effective[effective_count] = snapshot.streams[i];
			effective[effective_count].held = false;
			char key[VL_MAX_NAME * 3];
			stream_identity(&snapshot.streams[i], key, sizeof(key));
			size_t live_count = 0;
			for (size_t j = 0; j < snapshot.stream_count; j++) {
				char other[VL_MAX_NAME * 3];
				stream_identity(&snapshot.streams[j], other,
					sizeof(other));
				if (strcmp(key, other) == 0) {
					live_count++;
				}
			}
			// Count streams with this identity that were already live
			// before this update. Fallback matching is only allowed when
			// more streams are live now than survived, i.e. something
			// came back. Otherwise a placeholder would be absorbed by a
			// sibling while another stream is still missing, shrinking
			// the group.
			size_t survivors = 0;
			for (size_t j = 0; j < state->last_stream_count; j++) {
				char other[VL_MAX_NAME * 3];
				stream_identity(&state->last_streams[j], other,
					sizeof(other));
				if (strcmp(key, other) != 0) {
					continue;
				}
				for (size_t k = 0; k < snapshot.stream_count; k++) {
					if (snapshot.streams[k].index ==
							state->last_streams[j].index) {
						survivors++;
						break;
					}
				}
			}
			bool allow_fallback = live_count > survivors;
			bool survived = stream_index_present(state->last_streams,
				state->last_stream_count,
				snapshot.streams[i].index);
			// Prefer a held entry with the same index; otherwise fall
			// back to any unmatched entry with the same identity. A
			// surviving stream must not absorb the placeholder of a
			// vanished sibling, and a live index must not be taken as
			// a fallback.
			struct vlmx_held_stream *held = NULL;
			for (int pass = 0; pass < 2 && held == NULL; pass++) {
				for (int h = 0; h < VLMX_MAX_OVERRIDES; h++) {
					struct vlmx_held_stream *candidate =
						&state->held_streams[h];
					if (!candidate->valid || candidate->matched ||
							strcmp(candidate->key, key) != 0) {
						continue;
					}
					if (pass == 0 && candidate->index !=
							snapshot.streams[i].index) {
						continue;
					}
					if (pass == 1 &&
							(!allow_fallback || survived ||
							stream_index_present(
								snapshot.streams,
								snapshot.stream_count,
								candidate->index))) {
						continue;
					}
					held = candidate;
					break;
				}
			}
			if (held != NULL) {
				// Stream reappeared with a (possibly) new index:
				// move any key anchored to the old row to the new
				// one, then refresh the hold entry.
				held->matched = true;
				remap_key_index(state, held->index,
					snapshot.streams[i].index);
				held->index = snapshot.streams[i].index;
				held->volume = snapshot.streams[i].volume;
				held->mute = snapshot.streams[i].mute;
				held->media_target =
					snapshot.streams[i].media_target;
				snprintf(held->label, sizeof(held->label), "%s",
					snapshot.streams[i].label);
				held->expires_ms = hold_expires;
			}
			effective_count++;
		}
		for (int i = 0; i < VLMX_MAX_OVERRIDES; i++) {
			struct vlmx_held_stream *held = &state->held_streams[i];
			if (!held->valid || held->matched ||
					now >= held->expires_ms) {
				continue;
			}
			effective[effective_count] = (struct vlmx_audio_stream){
				.index = held->index,
				.media_target = held->media_target,
				.volume = held->volume,
				.mute = held->mute,
				.held = true,
			};
			snprintf(effective[effective_count].label,
				sizeof(effective[effective_count].label), "%s",
				held->label);
			effective_count++;
		}
		if (effective_count > 1) {
			qsort(effective, effective_count, sizeof(*effective),
				stream_index_cmp);
		}
	}
	remember_streams(state, snapshot.streams, snapshot.stream_count);

	struct vlmx_audio_snapshot view = snapshot;
	if (effective != NULL) {
		view.streams = effective;
		view.stream_count = effective_count;
	}

	struct vlmx_row *new_rows = NULL;
	size_t new_count = 0;
	size_t new_cap = 0;

	uint32_t sink_group = 0;
	if (state->config.group_streams && state->config.show_sink &&
			snapshot.sink.present && state->config.show_streams &&
			view.stream_count > 0) {
		sink_group = stream_group_id(state, "device:sink");
	}
	if (state->config.show_sink && snapshot.sink.present) {
		struct vlmx_row row = {
			.kind = VL_ROW_SINK,
			.index = snapshot.sink.index,
			.container_id = sink_group,
			.volume = snapshot.sink.volume,
			.mute = snapshot.sink.mute,
		};
		snprintf(row.label, sizeof(row.label), "%s",
			state->config.sink_label);
		append_row(state, &new_rows, &new_count, &new_cap, row);
	}
	size_t stream_start = new_count;
	append_stream_rows(state, &view, &new_rows, &new_count,
		&new_cap);
	if (sink_group != 0) {
		for (size_t i = stream_start; i < new_count; i++) {
			new_rows[i].container_id = sink_group;
		}
	}

	uint32_t source_group = 0;
	if (state->config.group_streams && state->config.show_source &&
			snapshot.source.present &&
			state->config.show_source_streams &&
			snapshot.source_stream_count > 0) {
		source_group = stream_group_id(state, "device:source");
	}
	if (state->config.show_source && snapshot.source.present) {
		struct vlmx_row row = {
			.kind = VL_ROW_SOURCE,
			.index = snapshot.source.index,
			.container_id = source_group,
			.volume = snapshot.source.volume,
			.mute = snapshot.source.mute,
		};
		snprintf(row.label, sizeof(row.label), "%s",
			state->config.source_label);
		append_row(state, &new_rows, &new_count, &new_cap, row);
	}
	if (state->config.show_source_streams) {
		for (size_t i = 0; i < snapshot.source_stream_count; i++) {
			struct vlmx_row row = {
				.kind = VL_ROW_SOURCE_STREAM,
				.index = snapshot.source_streams[i].index,
				.container_id = source_group,
				.media_target = snapshot.source_streams[i].media_target,
				.volume = snapshot.source_streams[i].volume,
				.mute = snapshot.source_streams[i].mute,
			};
			stream_row_label(snapshot.source_streams,
				snapshot.source_stream_count, i, row.label,
				sizeof(row.label));
			append_row(state, &new_rows, &new_count, &new_cap, row);
		}
	}
	if (new_count == 0) {
		struct vlmx_row row = {
			.kind = VL_ROW_MESSAGE,
			.index = 0,
			.volume = 0,
			.mute = false,
		};
		snprintf(row.label, sizeof(row.label), "%s",
			snapshot.ready ? "No audio devices" : "No audio server");
		append_row(state, &new_rows, &new_count, &new_cap, row);
	}

	audio_snapshot_free(&snapshot);
	free(effective);

	// Drop flags on overrides that have been confirmed by the server, and
	// remove overrides that no longer match anything.
	for (size_t i = 0; i < new_count; i++) {
		struct vlmx_key key = vlmx_row_key(&new_rows[i]);
		struct vlmx_override *ov = find_override(state, key);
		if (ov != NULL && !ov->has_volume && !ov->has_mute) {
			memset(ov, 0, sizeof(*ov));
		}
	}

	validate_key(&state->hovered, new_rows, new_count);
	validate_key(&state->selected, new_rows, new_count);
	validate_key(&state->drag_key, new_rows, new_count);
	validate_key(&state->press_mute_key, new_rows, new_count);
	validate_key(&state->media_hovered, new_rows, new_count);
	validate_key(&state->media_pressed, new_rows, new_count);
	if (!state->media_hovered.valid) {
		state->media_hovered_button = -1;
	}
	if (!state->media_pressed.valid) {
		state->media_pressed_button = -1;
	}
	if (!state->drag_key.valid) {
		state->dragging = false;
	}

	bool changed = !rows_equal(state->rows, state->row_count, new_rows,
		new_count);
	if (changed) {
		free(state->rows);
		state->rows = new_rows;
		state->row_count = new_count;
	} else {
		free(new_rows);
	}
	if (prefer_initial_selection(state)) {
		changed = true;
	}
	return changed;
}

void state_panel_content_changed(struct vlmx_state *state) {
	struct vlmx_surface *panel = state->panel;
	if (panel == NULL) {
		return;
	}
	int req_w = 0;
	int req_h = 0;
	panel_required_size(state, &req_w, &req_h);
	if (!panel->configured || req_w != panel->requested_width ||
			req_h != panel->requested_height) {
		panel->requested_width = req_w;
		panel->requested_height = req_h;
		zwlr_layer_surface_v1_set_size(panel->layer_surface, req_w, req_h);
		wl_surface_commit(panel->wl_surface);
		return;
	}
	surface_mark_dirty(panel);
}

void state_mark_panel_dirty(struct vlmx_state *state) {
	if (state->panel != NULL) {
		surface_mark_dirty(state->panel);
	}
}

bool state_media_controls_visible(const struct vlmx_state *state) {
	if (!state->config.show_media_controls) {
		return false;
	}
	for (size_t i = 0; i < state->row_count; i++) {
		const struct vlmx_row *row = &state->rows[i];
		if (!row->media_controls || row->held) {
			continue;
		}
		struct vlmx_key key = vlmx_row_key(row);
		if (vlmx_key_eq(key, state->hovered) ||
				vlmx_key_eq(key, state->selected)) {
			return true;
		}
	}
	return false;
}

static void reset_pointer_state(struct vlmx_state *state) {
	state->selection_touched = false;
	state->media_hovered = vlmx_key_none();
	state->media_hovered_button = -1;
	state->media_pressed = vlmx_key_none();
	state->media_pressed_button = -1;
	state->hovered = vlmx_key_none();
	state->selected = vlmx_key_none();
	state->drag_key = vlmx_key_none();
	state->press_mute_key = vlmx_key_none();
	state->dragging = false;
	state->scroll_accum = 0;
	state->volume_accum = 0;
	state->scroll_offset = 0;
	state->label_scroll_active = false;
	state->label_scroll_key = vlmx_key_none();
	state->label_scroll_width = 0;
	state->label_scroll_max = 0;
	state->label_scroll_offset = 0;
	state->label_scroll_dir = 1;
	state->label_scroll_hold = 0;
	state->label_scroll_next_ms = 0;
	state_repeat_stop(state);
}

static void select_initial_row(struct vlmx_state *state) {
	size_t chosen = SIZE_MAX;
	for (size_t i = 0; i < state->row_count; i++) {
		enum vlmx_row_kind kind = state->rows[i].kind;
		if (kind == VL_ROW_SINK) {
			chosen = i;
			break;
		}
		if (chosen == SIZE_MAX && kind != VL_ROW_MESSAGE) {
			chosen = i;
		}
	}
	if (chosen != SIZE_MAX) {
		struct vlmx_key key = vlmx_row_key(&state->rows[chosen]);
		state->hovered = key;
		state->selected = key;
	}
}

void state_show(struct vlmx_state *state) {
	if (state->visible) {
		return;
	}
	state->visible = true;
	state_timeout_reset(state);
	reset_pointer_state(state);
	state_sync_rows(state);
	select_initial_row(state);
	if (state->config.close_on_click_outside) {
		surface_create_backdrop(state);
	}
	surface_create_panel(state);
}

void state_hide(struct vlmx_state *state) {
	if (!state->visible && state->panel == NULL &&
			state->backdrop == NULL) {
		return;
	}
	state->visible = false;
	if (state->backdrop != NULL) {
		struct vlmx_surface *backdrop = state->backdrop;
		state->backdrop = NULL;
		surface_destroy(backdrop);
	}
	if (state->panel != NULL) {
		struct vlmx_surface *panel = state->panel;
		state->panel = NULL;
		surface_destroy(panel);
	}
	reset_pointer_state(state);
}

static bool build_reloaded_config(struct vlmx_state *state,
		struct vlmx_config *new_config) {
	config_init_defaults(new_config);
	bool ok;
	if (state->config_path != NULL) {
		ok = config_load_file_required(new_config, state->config_path);
	} else {
		char *path = config_default_path();
		ok = config_load_file(new_config, path);
		free(path);
	}
	if (ok) {
		ok = config_apply_overrides(new_config,
			state->cli_overrides, state->cli_override_count);
	}
	if (ok) {
		ok = config_apply_overrides(new_config,
			state->dynamic_overrides,
			state->dynamic_override_count);
	}
	if (!ok) {
		config_finish(new_config);
	}
	return ok;
}

bool state_reload_config(struct vlmx_state *state) {
	struct vlmx_config new_config;
	if (!build_reloaded_config(state, &new_config)) {
		return false;
	}
	bool was_visible = state->visible;
	if (was_visible) {
		state_hide(state);
	}
	config_finish(&state->config);
	state->config = new_config;
	state_sync_rows(state);
	if (was_visible) {
		state_show(state);
	}
	return true;
}

static bool config_needs_surface_recreate(const struct vlmx_config *old_config,
		const struct vlmx_config *new_config) {
	const char *old_output = old_config->output != NULL ?
		old_config->output : "";
	const char *new_output = new_config->output != NULL ?
		new_config->output : "";
	return strcmp(old_output, new_output) != 0 ||
		old_config->layer != new_config->layer ||
		old_config->anchor != new_config->anchor ||
		old_config->margin.top != new_config->margin.top ||
		old_config->margin.right != new_config->margin.right ||
		old_config->margin.bottom != new_config->margin.bottom ||
		old_config->margin.left != new_config->margin.left ||
		old_config->keybinds != new_config->keybinds ||
		old_config->close_on_click_outside !=
			new_config->close_on_click_outside;
}

bool state_apply_config_overrides(struct vlmx_state *state,
		const struct vlmx_config_override *overrides, size_t count) {
	if (state == NULL || (overrides == NULL && count > 0)) {
		return false;
	}
	if (count == 0) {
		return true;
	}
	struct vlmx_config validator;
	config_init_defaults(&validator);
	for (size_t i = 0; i < count; i++) {
		if (!config_apply_option(&validator, overrides[i].name,
				overrides[i].value)) {
			config_finish(&validator);
			return false;
		}
	}
	config_finish(&validator);

	// Options given with this command replace options from earlier
	// invocations instead of accumulating with them.
	struct vlmx_config_override *new_overrides =
		calloc(count, sizeof(*new_overrides));
	if (new_overrides == NULL) {
		return false;
	}
	for (size_t i = 0; i < count; i++) {
		new_overrides[i].name = strdup(overrides[i].name);
		new_overrides[i].value = strdup(overrides[i].value);
		if (new_overrides[i].name == NULL ||
				new_overrides[i].value == NULL) {
			for (size_t j = 0; j <= i; j++) {
				free(new_overrides[j].name);
				free(new_overrides[j].value);
			}
			free(new_overrides);
			return false;
		}
	}

	const struct vlmx_config_override *old_cli_overrides =
		state->cli_overrides;
	size_t old_cli_override_count = state->cli_override_count;
	struct vlmx_config_override *old_dynamic_overrides =
		state->dynamic_overrides;
	size_t old_dynamic_override_count = state->dynamic_override_count;
	size_t old_dynamic_override_capacity =
		state->dynamic_override_capacity;

	state->cli_overrides = NULL;
	state->cli_override_count = 0;
	state->dynamic_overrides = new_overrides;
	state->dynamic_override_count = count;
	state->dynamic_override_capacity = count;

	struct vlmx_config new_config;
	if (!build_reloaded_config(state, &new_config)) {
		state->cli_overrides = old_cli_overrides;
		state->cli_override_count = old_cli_override_count;
		state->dynamic_overrides = old_dynamic_overrides;
		state->dynamic_override_count = old_dynamic_override_count;
		state->dynamic_override_capacity = old_dynamic_override_capacity;
		for (size_t i = 0; i < count; i++) {
			free(new_overrides[i].name);
			free(new_overrides[i].value);
		}
		free(new_overrides);
		return false;
	}
	for (size_t i = 0; i < old_dynamic_override_count; i++) {
		free(old_dynamic_overrides[i].name);
		free(old_dynamic_overrides[i].value);
	}
	free(old_dynamic_overrides);
	bool recreate = config_needs_surface_recreate(&state->config,
		&new_config);
	bool was_visible = state->visible;
	if (recreate && was_visible) {
		state_hide(state);
	}
	config_finish(&state->config);
	state->config = new_config;
	state_sync_rows(state);
	if (was_visible) {
		if (recreate) {
			state_show(state);
		} else {
			state_panel_content_changed(state);
		}
	}
	return true;
}

static struct vlmx_row *row_by_index(struct vlmx_state *state, size_t idx) {
	if (idx >= state->row_count) {
		return NULL;
	}
	return &state->rows[idx];
}

static void finish_row_change(struct vlmx_state *state) {
	state_sync_rows(state);
	state_panel_content_changed(state);
}

static bool update_group_row(struct vlmx_state *state,
		struct vlmx_row *row, bool change_mute, int volume, bool mute) {
	if (row->kind != VL_ROW_STREAM_GROUP) {
		return false;
	}
	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_row *child = &state->rows[i];
		if (child->kind != VL_ROW_STREAM ||
				child->group_id != row->group_id) {
			continue;
		}
		struct vlmx_key key = vlmx_row_key(child);
		if (change_mute) {
			override_set_mute(state, key, mute);
			audio_set_mute(state->audio, child->kind, child->index,
				mute);
		} else {
			override_set_volume(state, key, volume);
			audio_set_volume(state->audio, child->kind, child->index,
				volume);
		}
	}
	finish_row_change(state);
	return true;
}

void state_set_row_volume(struct vlmx_state *state, size_t row_idx,
		int volume) {
	struct vlmx_row *row = row_by_index(state, row_idx);
	if (row == NULL || row->kind == VL_ROW_MESSAGE || row->held) {
		return;
	}
	volume = clamp_int(volume, 0,
		config_max_volume_for_kind(&state->config, row->kind));
	if (update_group_row(state, row, false, volume, false)) {
		return;
	}
	struct vlmx_key key = vlmx_row_key(row);
	override_set_volume(state, key, volume);
	audio_set_volume(state->audio, row->kind, row->index, volume);
	finish_row_change(state);
}

void state_adjust_row_volume(struct vlmx_state *state, size_t row_idx,
		int delta) {
	struct vlmx_row *row = row_by_index(state, row_idx);
	if (row == NULL || row->kind == VL_ROW_MESSAGE) {
		return;
	}
	state_set_row_volume(state, row_idx, row->volume + delta);
}

void state_toggle_row_mute(struct vlmx_state *state, size_t row_idx) {
	struct vlmx_row *row = row_by_index(state, row_idx);
	if (row == NULL || row->kind == VL_ROW_MESSAGE || row->held) {
		return;
	}
	bool mute = !row->mute;
	if (update_group_row(state, row, true, 0, mute)) {
		return;
	}
	struct vlmx_key key = vlmx_row_key(row);
	override_set_mute(state, key, mute);
	audio_set_mute(state->audio, row->kind, row->index, mute);
	finish_row_change(state);
}

bool vlmx_command_apply(struct vlmx_state *state,
		const struct vlmx_command *command) {
	if (state == NULL || state->audio == NULL || command == NULL ||
			(command->kind != VL_ROW_SINK &&
			 command->kind != VL_ROW_SOURCE) ||
			command->action == VL_COMMAND_NONE) {
		return false;
	}
	struct vlmx_audio_snapshot snapshot;
	audio_snapshot(state->audio, &snapshot);
	struct vlmx_audio_device device =
		command->kind == VL_ROW_SINK ? snapshot.sink : snapshot.source;
	bool available = snapshot.ready && device.present;
	audio_snapshot_free(&snapshot);
	if (!available) {
		fprintf(stderr, "vlmx: default %s is unavailable\n",
			command->kind == VL_ROW_SINK ? "sink" : "source");
		return false;
	}

	uint64_t now = vlmx_now_ms();
	prune_overrides(state, now);
	struct vlmx_key key = {
		.kind = command->kind,
		.index = device.index,
		.valid = true,
	};
	struct vlmx_override *ov = find_override(state, key);
	int current_volume = ov != NULL && ov->has_volume ?
		ov->volume : device.volume;
	bool current_mute = ov != NULL && ov->has_mute ?
		ov->mute : device.mute;
	bool changed = false;
	if (command->action == VL_COMMAND_VOLUME_UP ||
			command->action == VL_COMMAND_VOLUME_DOWN) {
		int amount = command->amount > 0 ?
			command->amount : state->config.volume_step;
		int delta = command->action == VL_COMMAND_VOLUME_UP ?
			amount : -amount;
		int max_volume = config_max_volume_for_kind(&state->config,
			command->kind);
		int target = clamp_int(current_volume + delta, 0, max_volume);
		if (target != current_volume) {
			override_set_volume(state, key, target);
			audio_set_volume(state->audio, command->kind,
				device.index, target);
			changed = true;
		}
	} else {
		bool target_mute = command->action == VL_COMMAND_MUTE_TOGGLE ?
			!current_mute : command->action == VL_COMMAND_MUTE_ON;
		if (target_mute != current_mute) {
			override_set_mute(state, key, target_mute);
			audio_set_mute(state->audio, command->kind,
				device.index, target_mute);
			changed = true;
		}
	}
	if (changed) {
		state_sync_rows(state);
		if (state->visible) {
			state_panel_content_changed(state);
		}
	}
	return true;
}

static ssize_t row_index_for_key(const struct vlmx_state *state,
		struct vlmx_key key) {
	for (size_t i = 0; i < state->row_count; i++) {
		if (vlmx_key_eq(vlmx_row_key(&state->rows[i]), key)) {
			return (ssize_t)i;
		}
	}
	return -1;
}

static void ensure_selected_visible(struct vlmx_state *state) {
	struct vlmx_surface *panel = state->panel;
	if (panel == NULL || !panel->configured) {
		return;
	}
	ensure_panel_layout(state);
	ssize_t idx = row_index_for_key(state, state->selected);
	if (idx < 0) {
		return;
	}
	struct vlmx_row *row = &state->rows[idx];
	int offset = state->scroll_offset;
	int view = state->layout.inner_h;
	if (row->y < offset) {
		offset = row->y;
	} else if (row->y + row->height > offset + view) {
		offset = row->y + row->height - view;
	}
	offset = clamp_int(offset, 0, state->layout.scroll_max);
	if (offset != state->scroll_offset) {
		state->scroll_offset = offset;
		surface_mark_dirty(panel);
	}
}

static bool row_is_interactive(const struct vlmx_row *row) {
	return row->kind != VL_ROW_MESSAGE && !row->held;
}

void state_select_step(struct vlmx_state *state, int dir) {
	ssize_t current = row_index_for_key(state, state->selected);
	ssize_t next = -1;
	if (current < 0) {
		if (dir >= 0) {
			for (size_t i = 0; i < state->row_count; i++) {
				if (row_is_interactive(&state->rows[i])) {
					next = (ssize_t)i;
					break;
				}
			}
		} else {
			for (ssize_t i = (ssize_t)state->row_count - 1; i >= 0; i--) {
				if (row_is_interactive(&state->rows[i])) {
					next = i;
					break;
				}
			}
		}
	} else {
		int step = dir >= 0 ? 1 : -1;
		for (ssize_t i = current + step; i >= 0 &&
				i < (ssize_t)state->row_count; i += step) {
			if (row_is_interactive(&state->rows[i])) {
				next = i;
				break;
			}
		}
	}
	if (next < 0) {
		return;
	}
	state->selected = vlmx_row_key(&state->rows[next]);
	ensure_selected_visible(state);
	state_mark_panel_dirty(state);
}

void state_adjust_selected(struct vlmx_state *state, int dir, bool fine) {
	ssize_t idx = row_index_for_key(state, state->selected);
	if (idx < 0) {
		state_select_step(state, dir);
		idx = row_index_for_key(state, state->selected);
	}
	if (idx < 0) {
		return;
	}
	int step = fine ? 1 : state->config.volume_step;
	state_adjust_row_volume(state, (size_t)idx, dir * step);
	ensure_selected_visible(state);
}

void state_toggle_selected_mute(struct vlmx_state *state) {
	ssize_t idx = row_index_for_key(state, state->selected);
	if (idx < 0) {
		return;
	}
	state_toggle_row_mute(state, (size_t)idx);
}

void state_media_command(struct vlmx_state *state, struct vlmx_key row_key,
		enum vlmx_media_button button) {
	enum vlmx_media_command command;
	switch (button) {
	case VL_MEDIA_PREVIOUS:
		command = VL_MEDIA_CMD_PREVIOUS;
		break;
	case VL_MEDIA_PLAY_PAUSE:
		command = VL_MEDIA_CMD_PLAY_PAUSE;
		break;
	case VL_MEDIA_NEXT:
		command = VL_MEDIA_CMD_NEXT;
		break;
	default:
		return;
	}
	ssize_t idx = row_index_for_key(state, row_key);
	if (idx < 0) {
		return;
	}
	media_target_command(state->media, &state->rows[idx].media_target,
		command);
}

static void media_selected(struct vlmx_state *state,
		enum vlmx_media_button button) {
	ssize_t idx = row_index_for_key(state, state->selected);
	if (idx < 0 || !state->rows[idx].media_controls) {
		return;
	}
	struct vlmx_row *row = &state->rows[idx];
	struct vlmx_key key = vlmx_row_key(row);
	state_media_command(state, key, button);
}

static bool key_repeats(uint32_t key) {
	switch (key) {
	case KEY_UP:
	case KEY_DOWN:
	case KEY_LEFT:
	case KEY_RIGHT:
	case KEY_K:
	case KEY_J:
	case KEY_H:
	case KEY_L:
	case KEY_PAGEUP:
	case KEY_PAGEDOWN:
		return true;
	default:
		return false;
	}
}

static void perform_key_action(struct vlmx_state *state, uint32_t key,
		bool shift) {
	switch (key) {
	case KEY_ESC:
		state_request_exit(state);
		break;
	case KEY_UP:
	case KEY_K:
		state_select_step(state, -1);
		break;
	case KEY_DOWN:
	case KEY_J:
		state_select_step(state, 1);
		break;
	case KEY_LEFT:
	case KEY_H:
		state_adjust_selected(state, -1, shift);
		break;
	case KEY_RIGHT:
	case KEY_L:
		state_adjust_selected(state, 1, shift);
		break;
	case KEY_M:
		state_toggle_selected_mute(state);
		break;
	case KEY_SPACE:
		media_selected(state, VL_MEDIA_PLAY_PAUSE);
		break;
	case KEY_COMMA:
		media_selected(state, VL_MEDIA_PREVIOUS);
		break;
	case KEY_DOT:
		media_selected(state, VL_MEDIA_NEXT);
		break;
	case KEY_PAGEUP:
		state_scroll(state, -state->config.scroll_step);
		break;
	case KEY_PAGEDOWN:
		state_scroll(state, state->config.scroll_step);
		break;
	case KEY_HOME:
		state->scroll_offset = 0;
		state_mark_panel_dirty(state);
		break;
	case KEY_END:
		if (state->panel != NULL && state->panel->configured) {
			layout_rows(state, state->scratch_pango, state->panel->width,
				state->panel->height);
			state->scroll_offset = state->layout.scroll_max;
			state_mark_panel_dirty(state);
		}
		break;
	default:
		break;
	}
}

void state_handle_key(struct vlmx_state *state, uint32_t key, bool pressed,
		bool shift) {
	if (pressed) {
		if (!state->visible) {
			return;
		}
		state_timeout_reset(state);
		state->selection_touched = true;
		// Ignore compositor repeat events; the client-side timer below
		// handles held keys.
		if (state->pressed_key_valid && state->pressed_key == key) {
			return;
		}
		state->pressed_key = key;
		state->pressed_key_valid = true;
		state->repeat_shift = shift;
		perform_key_action(state, key, shift);
		if (state->running && key_repeats(key)) {
			state->repeat_active = true;
			state->repeat_next_ms = vlmx_now_ms() +
				(uint64_t)state->repeat_delay_ms;
		} else {
			state->repeat_active = false;
		}
	} else if (state->pressed_key_valid && state->pressed_key == key) {
		state->pressed_key_valid = false;
		state->repeat_active = false;
	}
}

void state_timeout_reset(struct vlmx_state *state) {
	if (state->config.timeout_ms > 0) {
		state->timeout_deadline_ms = vlmx_now_ms() +
			(uint64_t)state->config.timeout_ms;
	} else {
		state->timeout_deadline_ms = 0;
	}
}

void state_set_repeat_info(struct vlmx_state *state, int rate, int delay) {
	if (delay > 0) {
		state->repeat_delay_ms = delay;
	}
	if (rate > 0) {
		int rate_ms = 1000 / rate;
		if (rate_ms < 1) {
			rate_ms = 1;
		}
		state->repeat_rate_ms = rate_ms;
	}
}

void state_scroll(struct vlmx_state *state, double amount) {
	struct vlmx_surface *panel = state->panel;
	if (panel == NULL || !panel->configured) {
		return;
	}
	ensure_panel_layout(state);
	int delta = (int)amount;
	int offset = clamp_int(state->scroll_offset + delta, 0,
		state->layout.scroll_max);
	if (offset != state->scroll_offset) {
		state->scroll_offset = offset;
		surface_mark_dirty(panel);
	}
}

int state_next_timeout_ms(struct vlmx_state *state) {
	int timeout = -1;
	if (state->repeat_active) {
		uint64_t now = vlmx_now_ms();
		timeout = state->repeat_next_ms > now ?
			(int)(state->repeat_next_ms - now) : 0;
	}
	for (size_t i = 0; i < VLMX_MAX_OVERRIDES; i++) {
		struct vlmx_override *ov = &state->overrides[i];
		if (ov->key.valid && (ov->has_volume || ov->has_mute)) {
			if (timeout < 0 || timeout > 100) {
				timeout = 100;
			}
			break;
		}
	}
	if (state->label_scroll_active) {
		uint64_t now = vlmx_now_ms();
		int scroll_timeout = state->label_scroll_next_ms > now ?
			(int)(state->label_scroll_next_ms - now) : 0;
		if (timeout < 0 || scroll_timeout < timeout) {
			timeout = scroll_timeout;
		}
	}
	if (state->config.stream_hold_ms > 0) {
		uint64_t now = vlmx_now_ms();
		for (int i = 0; i < VLMX_MAX_OVERRIDES; i++) {
			struct vlmx_held_stream *held = &state->held_streams[i];
			if (!held->valid || held->matched) {
				continue;
			}
			int hold_timeout = held->expires_ms > now ?
				(int)(held->expires_ms - now) : 0;
			if (timeout < 0 || hold_timeout < timeout) {
				timeout = hold_timeout;
			}
		}
	}
	if (state->visible && state->config.timeout_ms > 0) {
		uint64_t now = vlmx_now_ms();
		int idle_timeout = state->timeout_deadline_ms > now ?
			(int)(state->timeout_deadline_ms - now) : 0;
		if (timeout < 0 || idle_timeout < timeout) {
			timeout = idle_timeout;
		}
	}
	return timeout;
}

void state_tick(struct vlmx_state *state) {
	uint64_t now = vlmx_now_ms();
	if (state->repeat_active && now >= state->repeat_next_ms) {
		perform_key_action(state, state->pressed_key,
			state->repeat_shift);
		if (!state->running) {
			state_repeat_stop(state);
		} else {
			state_timeout_reset(state);
			state->repeat_next_ms = now + state->repeat_rate_ms;
		}
	}
	if (state->visible && state->config.timeout_ms > 0 &&
			now >= state->timeout_deadline_ms) {
		state_request_exit(state);
		return;
	}

	bool removed = prune_overrides(state, now);
	bool held_removed = prune_held_streams(state, now);
	if (removed || held_removed) {
		bool changed = state_sync_rows(state);
		if (changed || state->visible) {
			state_panel_content_changed(state);
		}
	}
	if (state->label_scroll_active &&
			now >= state->label_scroll_next_ms) {
		state->label_scroll_next_ms = now +
			VLMX_LABEL_SCROLL_STEP_MS;
		if (state->label_scroll_hold > 0) {
			state->label_scroll_hold--;
		} else {
			int next = state->label_scroll_offset +
				state->label_scroll_dir *
				VLMX_LABEL_SCROLL_STEP_PX;
			if (next >= state->label_scroll_max) {
				next = state->label_scroll_max;
				state->label_scroll_dir = -1;
				state->label_scroll_hold =
					VLMX_LABEL_SCROLL_END_HOLD;
			} else if (next <= 0) {
				next = 0;
				state->label_scroll_dir = 1;
				state->label_scroll_hold =
					VLMX_LABEL_SCROLL_START_HOLD;
			}
			state->label_scroll_offset = next;
		}
		state_mark_panel_dirty(state);
	}
}
