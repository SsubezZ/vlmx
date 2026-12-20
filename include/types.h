#ifndef VLMX_TYPES_H
#define VLMX_TYPES_H

#include <ctype.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VL_MAX_LABEL 128
#define VL_MAX_NAME 256

enum vlmx_row_kind {
	VL_ROW_SINK,
	VL_ROW_STREAM,
	VL_ROW_STREAM_GROUP,
	VL_ROW_SOURCE,
	VL_ROW_SOURCE_STREAM,
	VL_ROW_MESSAGE,
};

enum vlmx_media_button {
	VL_MEDIA_PREVIOUS,
	VL_MEDIA_PLAY_PAUSE,
	VL_MEDIA_NEXT,
	VL_MEDIA_BUTTON_COUNT,
};

enum vlmx_media_command {
	VL_MEDIA_CMD_PREVIOUS,
	VL_MEDIA_CMD_PLAY_PAUSE,
	VL_MEDIA_CMD_NEXT,
};

struct vlmx_rect {
	double x;
	double y;
	double w;
	double h;
};

struct vlmx_key {
	enum vlmx_row_kind kind;
	uint32_t index;
	bool valid;
};

static inline bool vlmx_key_eq(struct vlmx_key a, struct vlmx_key b) {
	return a.valid && b.valid && a.kind == b.kind && a.index == b.index;
}

static inline bool vlmx_key_same(struct vlmx_key a, struct vlmx_key b) {
	return a.valid == b.valid && (!a.valid || vlmx_key_eq(a, b));
}

static inline struct vlmx_key vlmx_key_none(void) {
	return (struct vlmx_key){0};
}

struct vlmx_directional {
	int top;
	int right;
	int bottom;
	int left;
};

struct vlmx_audio_device {
	bool present;
	uint32_t index;
	int channels;
	int volume;
	bool mute;
};

struct vlmx_media_target {
	char app_name[VL_MAX_NAME];
	char app_binary[VL_MAX_NAME];
	char app_id[VL_MAX_NAME];
	char media_name[VL_MAX_NAME];
};

static inline void vlmx_normalize_identity(const char *input, char *out,
		size_t out_size) {
	if (out_size == 0) {
		return;
	}
	size_t j = 0;
	for (const unsigned char *c = (const unsigned char *)input;
			c != NULL && *c != '\0' && j + 1 < out_size; c++) {
		if (isalnum(*c)) {
			out[j++] = (char)tolower(*c);
		}
	}
	out[j] = '\0';
}

static inline bool vlmx_media_target_has_identity(
		const struct vlmx_media_target *target) {
	if (target == NULL) {
		return false;
	}
	return target->app_name[0] != '\0' ||
		target->app_binary[0] != '\0' ||
		target->app_id[0] != '\0' ||
		target->media_name[0] != '\0';
}

struct vlmx_audio_stream {
	uint32_t index;
	char label[VL_MAX_LABEL];
	struct vlmx_media_target media_target;
	int channels;
	int volume;
	bool mute;
	bool held; // Placeholder kept while a stream is temporarily gone
	bool corked; // Paused stream; keep its last real label
};

struct vlmx_audio_snapshot {
	bool ready;
	struct vlmx_audio_device sink;
	struct vlmx_audio_device source;
	struct vlmx_audio_stream *streams;
	size_t stream_count;
	struct vlmx_audio_stream *source_streams;
	size_t source_stream_count;
};

#endif
