#include <errno.h>
#include <math.h>
#include <pulse/pulseaudio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include "vlmx.h"

struct vlmx_audio {
	pa_threaded_mainloop *mainloop;
	pa_context *context;
	bool started;
	bool ready;
	bool context_failed;
	int wake_fd;
	uint64_t retry_at_ms;

	// The following fields are protected by the PulseAudio mainloop lock.
	bool has_sink;
	bool has_source;
	struct vlmx_audio_device sink;
	struct vlmx_audio_device source;
	char default_sink_name[VL_MAX_NAME];
	char default_source_name[VL_MAX_NAME];
	struct vlmx_audio_stream *streams;
	size_t stream_count;
	size_t stream_capacity;
	struct vlmx_audio_stream *source_streams;
	size_t source_stream_count;
	size_t source_stream_capacity;
};

static void audio_signal(struct vlmx_audio *audio) {
	if (audio->wake_fd < 0) {
		return;
	}
	uint64_t one = 1;
	ssize_t ret = write(audio->wake_fd, &one, sizeof(one));
	(void)ret;
}

static int cvolume_percent(const pa_cvolume *volume) {
	if (volume == NULL || volume->channels == 0) {
		return 0;
	}
	pa_volume_t avg = pa_cvolume_avg(volume);
	long percent = lround((double)avg * 100.0 / (double)PA_VOLUME_NORM);
	if (percent < 0) {
		percent = 0;
	}
	if (percent > 10000) {
		percent = 10000;
	}
	return (int)percent;
}

static pa_volume_t percent_to_volume(int percent) {
	if (percent < 0) {
		percent = 0;
	}
	if (percent > 10000) {
		percent = 10000;
	}
	return (pa_volume_t)((uint64_t)percent * PA_VOLUME_NORM / 100);
}

static void clear_model_locked(struct vlmx_audio *audio) {
	free(audio->streams);
	audio->streams = NULL;
	audio->stream_count = 0;
	audio->stream_capacity = 0;
	free(audio->source_streams);
	audio->source_streams = NULL;
	audio->source_stream_count = 0;
	audio->source_stream_capacity = 0;
	audio->has_sink = false;
	audio->has_source = false;
	memset(&audio->sink, 0, sizeof(audio->sink));
	memset(&audio->source, 0, sizeof(audio->source));
	audio->default_sink_name[0] = '\0';
	audio->default_source_name[0] = '\0';
}

static void request_sink_info_locked(struct vlmx_audio *audio);
static void request_source_info_locked(struct vlmx_audio *audio);

static void server_info_cb(pa_context *context, const pa_server_info *info,
		void *userdata) {
	struct vlmx_audio *audio = userdata;
	if (info == NULL) {
		return;
	}
	const char *sink_name = info->default_sink_name != NULL ?
		info->default_sink_name : "";
	const char *source_name = info->default_source_name != NULL ?
		info->default_source_name : "";
	bool sink_changed = strcmp(sink_name, audio->default_sink_name) != 0;
	bool source_changed = strcmp(source_name, audio->default_source_name) != 0;
	if (sink_changed) {
		snprintf(audio->default_sink_name, sizeof(audio->default_sink_name),
			"%s", sink_name);
		audio->has_sink = false;
	}
	if (source_changed) {
		snprintf(audio->default_source_name,
			sizeof(audio->default_source_name), "%s", source_name);
		audio->has_source = false;
	}
	if (sink_changed && sink_name[0] == '\0') {
		memset(&audio->sink, 0, sizeof(audio->sink));
	}
	if (source_changed && source_name[0] == '\0') {
		memset(&audio->source, 0, sizeof(audio->source));
	}
	request_sink_info_locked(audio);
	request_source_info_locked(audio);
	audio_signal(audio);
}

static void sink_info_cb(pa_context *context, const pa_sink_info *info,
		int eol, void *userdata) {
	struct vlmx_audio *audio = userdata;
	if (info == NULL) {
		return;
	}
	if (strcmp(info->name, audio->default_sink_name) != 0) {
		return;
	}
	audio->sink.present = true;
	audio->sink.index = info->index;
	audio->sink.channels = info->volume.channels > 0 ?
		info->volume.channels : info->channel_map.channels;
	audio->sink.volume = cvolume_percent(&info->volume);
	audio->sink.mute = info->mute;
	audio->has_sink = true;
	audio_signal(audio);
}

static void source_info_cb(pa_context *context, const pa_source_info *info,
		int eol, void *userdata) {
	struct vlmx_audio *audio = userdata;
	if (info == NULL) {
		return;
	}
	if (strcmp(info->name, audio->default_source_name) != 0) {
		return;
	}
	audio->source.present = true;
	audio->source.index = info->index;
	audio->source.channels = info->volume.channels > 0 ?
		info->volume.channels : info->channel_map.channels;
	audio->source.volume = cvolume_percent(&info->volume);
	audio->source.mute = info->mute;
	audio->has_source = true;
	audio_signal(audio);
}

static void request_sink_info_locked(struct vlmx_audio *audio) {
	if (audio->context == NULL || !audio->ready) {
		return;
	}
	if (audio->default_sink_name[0] == '\0') {
		audio->has_sink = false;
		memset(&audio->sink, 0, sizeof(audio->sink));
		return;
	}
	pa_context_get_sink_info_by_name(audio->context, audio->default_sink_name,
		sink_info_cb, audio);
}

static void request_source_info_locked(struct vlmx_audio *audio) {
	if (audio->context == NULL || !audio->ready) {
		return;
	}
	if (audio->default_source_name[0] == '\0') {
		audio->has_source = false;
		memset(&audio->source, 0, sizeof(audio->source));
		return;
	}
	pa_context_get_source_info_by_name(audio->context,
		audio->default_source_name, source_info_cb, audio);
}

static const char *proplist_nonempty(const pa_proplist *proplist,
		const char *key) {
	if (proplist == NULL) {
		return NULL;
	}
	const char *value = pa_proplist_gets(proplist, key);
	return value != NULL && value[0] != '\0' ? value : NULL;
}

static void proplist_label(const pa_proplist *proplist, uint32_t index,
		char *out, size_t out_size) {
	const char *app = proplist_nonempty(proplist,
		PA_PROP_APPLICATION_NAME);
	const char *media = proplist_nonempty(proplist, PA_PROP_MEDIA_NAME);
	if (app != NULL && media != NULL && strcmp(app, media) != 0) {
		snprintf(out, out_size, "%s \xE2\x80\x94 %s", app, media);
		return;
	}
	const char *label = app != NULL ? app : media;
	if (label == NULL) {
		label = proplist_nonempty(proplist,
			PA_PROP_APPLICATION_PROCESS_BINARY);
	}
	if (label == NULL) {
		label = proplist_nonempty(proplist, PA_PROP_APPLICATION_ID);
	}
	if (label == NULL) {
		snprintf(out, out_size, "Stream %u", index);
		return;
	}
	snprintf(out, out_size, "%s", label);
}

static void proplist_copy_value(const pa_proplist *proplist,
		const char *key, char *out, size_t out_size) {
	const char *value = proplist_nonempty(proplist, key);
	snprintf(out, out_size, "%s", value != NULL ? value : "");
}

static void proplist_target(const pa_proplist *proplist,
		struct vlmx_media_target *target) {
	memset(target, 0, sizeof(*target));
	proplist_copy_value(proplist, PA_PROP_APPLICATION_NAME,
		target->app_name, sizeof(target->app_name));
	proplist_copy_value(proplist, PA_PROP_APPLICATION_PROCESS_BINARY,
		target->app_binary, sizeof(target->app_binary));
	proplist_copy_value(proplist, PA_PROP_APPLICATION_ID,
		target->app_id, sizeof(target->app_id));
	proplist_copy_value(proplist, PA_PROP_MEDIA_NAME,
		target->media_name, sizeof(target->media_name));
}

static struct vlmx_audio_stream *find_stream_locked(struct vlmx_audio *audio,
		uint32_t index) {
	for (size_t i = 0; i < audio->stream_count; i++) {
		if (audio->streams[i].index == index) {
			return &audio->streams[i];
		}
	}
	return NULL;
}

static void upsert_stream_locked(struct vlmx_audio *audio,
		const pa_sink_input_info *info) {
	struct vlmx_audio_stream *stream = find_stream_locked(audio, info->index);
	if (stream == NULL) {
		if (audio->stream_count == audio->stream_capacity) {
			size_t new_cap = audio->stream_capacity == 0 ?
				8 : audio->stream_capacity * 2;
			struct vlmx_audio_stream *new_streams = realloc(audio->streams,
				new_cap * sizeof(*new_streams));
			if (new_streams == NULL) {
				return;
			}
			audio->streams = new_streams;
			audio->stream_capacity = new_cap;
		}
		stream = &audio->streams[audio->stream_count++];
		memset(stream, 0, sizeof(*stream));
		stream->index = info->index;
	}
	proplist_label(info->proplist, info->index, stream->label,
		sizeof(stream->label));
	proplist_target(info->proplist, &stream->media_target);
	stream->channels = info->volume.channels > 0 ?
		info->volume.channels : 1;
	stream->volume = cvolume_percent(&info->volume);
	stream->mute = info->mute;
}

static void remove_stream_locked(struct vlmx_audio *audio, uint32_t index) {
	for (size_t i = 0; i < audio->stream_count; i++) {
		if (audio->streams[i].index == index) {
			if (i + 1 < audio->stream_count) {
				memmove(&audio->streams[i], &audio->streams[i + 1],
					(audio->stream_count - i - 1) *
					sizeof(*audio->streams));
			}
			audio->stream_count--;
			return;
		}
	}
}

static struct vlmx_audio_stream *find_source_stream_locked(
		struct vlmx_audio *audio, uint32_t index) {
	for (size_t i = 0; i < audio->source_stream_count; i++) {
		if (audio->source_streams[i].index == index) {
			return &audio->source_streams[i];
		}
	}
	return NULL;
}

static void upsert_source_stream_locked(struct vlmx_audio *audio,
		const pa_source_output_info *info) {
	struct vlmx_audio_stream *stream =
		find_source_stream_locked(audio, info->index);
	if (stream == NULL) {
		if (audio->source_stream_count == audio->source_stream_capacity) {
			size_t new_cap = audio->source_stream_capacity == 0 ?
				8 : audio->source_stream_capacity * 2;
			struct vlmx_audio_stream *new_streams =
				realloc(audio->source_streams,
					new_cap * sizeof(*new_streams));
			if (new_streams == NULL) {
				return;
			}
			audio->source_streams = new_streams;
			audio->source_stream_capacity = new_cap;
		}
		stream = &audio->source_streams[audio->source_stream_count++];
		memset(stream, 0, sizeof(*stream));
		stream->index = info->index;
	}
	proplist_label(info->proplist, info->index, stream->label,
		sizeof(stream->label));
	proplist_target(info->proplist, &stream->media_target);
	stream->channels = info->volume.channels > 0 ?
		info->volume.channels : 1;
	stream->volume = cvolume_percent(&info->volume);
	stream->mute = info->mute;
}

static void remove_source_stream_locked(struct vlmx_audio *audio,
		uint32_t index) {
	for (size_t i = 0; i < audio->source_stream_count; i++) {
		if (audio->source_streams[i].index == index) {
			if (i + 1 < audio->source_stream_count) {
				memmove(&audio->source_streams[i],
					&audio->source_streams[i + 1],
					(audio->source_stream_count - i - 1) *
					sizeof(*audio->source_streams));
			}
			audio->source_stream_count--;
			return;
		}
	}
}

static void source_output_info_cb(pa_context *context,
		const pa_source_output_info *info, int eol, void *userdata) {
	struct vlmx_audio *audio = userdata;
	if (info == NULL) {
		return;
	}
	upsert_source_stream_locked(audio, info);
	audio_signal(audio);
}

static void source_output_list_cb(pa_context *context,
		const pa_source_output_info *info, int eol, void *userdata) {
	struct vlmx_audio *audio = userdata;
	if (info != NULL) {
		upsert_source_stream_locked(audio, info);
	}
	if (eol) {
		audio_signal(audio);
	}
}

static void sink_input_info_cb(pa_context *context,
		const pa_sink_input_info *info, int eol, void *userdata) {
	struct vlmx_audio *audio = userdata;
	if (info == NULL) {
		return;
	}
	upsert_stream_locked(audio, info);
	audio_signal(audio);
}

static void sink_input_list_cb(pa_context *context,
		const pa_sink_input_info *info, int eol, void *userdata) {
	struct vlmx_audio *audio = userdata;
	if (info != NULL) {
		upsert_stream_locked(audio, info);
	}
	if (eol) {
		audio_signal(audio);
	}
}

static void subscribe_cb(pa_context *context, pa_subscription_event_type_t t,
		uint32_t index, void *userdata) {
	struct vlmx_audio *audio = userdata;
	pa_subscription_event_type_t facility =
		t & PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
	pa_subscription_event_type_t type = t & PA_SUBSCRIPTION_EVENT_TYPE_MASK;

	switch (facility) {
	case PA_SUBSCRIPTION_EVENT_SERVER:
		pa_context_get_server_info(audio->context, server_info_cb, audio);
		break;
	case PA_SUBSCRIPTION_EVENT_SINK:
	case PA_SUBSCRIPTION_EVENT_SOURCE:
		pa_context_get_server_info(audio->context, server_info_cb, audio);
		break;
	case PA_SUBSCRIPTION_EVENT_SINK_INPUT:
		if (type == PA_SUBSCRIPTION_EVENT_REMOVE) {
			remove_stream_locked(audio, index);
			audio_signal(audio);
		} else {
			pa_context_get_sink_input_info(audio->context, index,
				sink_input_info_cb, audio);
		}
		break;
	case PA_SUBSCRIPTION_EVENT_SOURCE_OUTPUT:
		if (type == PA_SUBSCRIPTION_EVENT_REMOVE) {
			remove_source_stream_locked(audio, index);
			audio_signal(audio);
		} else {
			pa_context_get_source_output_info(audio->context, index,
				source_output_info_cb, audio);
		}
		break;
	default:
		break;
	}
}

static void context_state_cb(pa_context *context, void *userdata) {
	struct vlmx_audio *audio = userdata;
	switch (pa_context_get_state(context)) {
	case PA_CONTEXT_READY:
		audio->ready = true;
		audio->context_failed = false;
		audio->retry_at_ms = 0;
		clear_model_locked(audio);
		pa_context_set_subscribe_callback(context, subscribe_cb, audio);
		pa_context_subscribe(context,
			PA_SUBSCRIPTION_MASK_SERVER |
			PA_SUBSCRIPTION_MASK_SINK |
			PA_SUBSCRIPTION_MASK_SOURCE |
			PA_SUBSCRIPTION_MASK_SINK_INPUT |
			PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT,
			NULL, NULL);
		pa_context_get_server_info(context, server_info_cb, audio);
		pa_context_get_sink_input_info_list(context, sink_input_list_cb,
			audio);
		pa_context_get_source_output_info_list(context,
			source_output_list_cb, audio);
		audio_signal(audio);
		break;
	case PA_CONTEXT_FAILED:
	case PA_CONTEXT_TERMINATED:
		audio->ready = false;
		audio->context_failed = true;
		audio_signal(audio);
		break;
	default:
		break;
	}
}

static bool connect_locked(struct vlmx_audio *audio) {
	audio->context = pa_context_new(
		pa_threaded_mainloop_get_api(audio->mainloop), "vlmx");
	if (audio->context == NULL) {
		return false;
	}
	pa_context_set_state_callback(audio->context, context_state_cb, audio);
	pa_context_set_subscribe_callback(audio->context, subscribe_cb, audio);
	if (pa_context_connect(audio->context, NULL, PA_CONTEXT_NOFLAGS,
			NULL) < 0) {
		pa_context_set_state_callback(audio->context, NULL, NULL);
		pa_context_set_subscribe_callback(audio->context, NULL, NULL);
		pa_context_unref(audio->context);
		audio->context = NULL;
		return false;
	}
	audio->retry_at_ms = vlmx_now_ms() + 5000;
	return true;
}

struct vlmx_audio *audio_create(void) {
	struct vlmx_audio *audio = calloc(1, sizeof(*audio));
	if (audio == NULL) {
		return NULL;
	}
	audio->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	if (audio->wake_fd < 0) {
		fprintf(stderr, "vlmx: eventfd: %s\n", strerror(errno));
		free(audio);
		return NULL;
	}
	audio->mainloop = pa_threaded_mainloop_new();
	if (audio->mainloop == NULL) {
		fprintf(stderr, "vlmx: failed to create PulseAudio mainloop\n");
		close(audio->wake_fd);
		free(audio);
		return NULL;
	}
	if (pa_threaded_mainloop_start(audio->mainloop) < 0) {
		fprintf(stderr, "vlmx: failed to start PulseAudio mainloop\n");
		pa_threaded_mainloop_free(audio->mainloop);
		close(audio->wake_fd);
		free(audio);
		return NULL;
	}
	audio->started = true;
	pa_threaded_mainloop_lock(audio->mainloop);
	if (!connect_locked(audio)) {
		audio->retry_at_ms = vlmx_now_ms() + 1000;
	}
	pa_threaded_mainloop_unlock(audio->mainloop);
	return audio;
}

void audio_destroy(struct vlmx_audio *audio) {
	if (audio == NULL) {
		return;
	}
	if (audio->mainloop != NULL) {
		if (audio->started) {
			pa_threaded_mainloop_lock(audio->mainloop);
			if (audio->context != NULL) {
				pa_context_set_state_callback(audio->context, NULL, NULL);
				pa_context_set_subscribe_callback(audio->context, NULL,
					NULL);
				pa_context_disconnect(audio->context);
			}
			pa_threaded_mainloop_unlock(audio->mainloop);
			pa_threaded_mainloop_stop(audio->mainloop);
		}
		pa_threaded_mainloop_lock(audio->mainloop);
		if (audio->context != NULL) {
			pa_context_unref(audio->context);
			audio->context = NULL;
		}
		clear_model_locked(audio);
		pa_threaded_mainloop_unlock(audio->mainloop);
		pa_threaded_mainloop_free(audio->mainloop);
	} else {
		free(audio->streams);
		free(audio->source_streams);
	}
	if (audio->wake_fd >= 0) {
		close(audio->wake_fd);
	}
	free(audio);
}

int audio_get_fd(struct vlmx_audio *audio) {
	return audio != NULL ? audio->wake_fd : -1;
}

void audio_handle_wakeup(struct vlmx_audio *audio) {
	if (audio == NULL || audio->wake_fd < 0) {
		return;
	}
	uint64_t value;
	while (read(audio->wake_fd, &value, sizeof(value)) > 0) {
		// Drain all pending wakeups.
	}
}

int audio_next_timeout_ms(struct vlmx_audio *audio) {
	if (audio == NULL) {
		return -1;
	}
	pa_threaded_mainloop_lock(audio->mainloop);
	bool ready = audio->ready && audio->context != NULL &&
		!audio->context_failed;
	pa_threaded_mainloop_unlock(audio->mainloop);
	return ready ? -1 : 250;
}

void audio_tick(struct vlmx_audio *audio) {
	if (audio == NULL) {
		return;
	}
	uint64_t now = vlmx_now_ms();
	pa_threaded_mainloop_lock(audio->mainloop);
	if (audio->context != NULL &&
			(audio->context_failed ||
			 (!audio->ready && audio->retry_at_ms > 0 &&
			  now >= audio->retry_at_ms))) {
		pa_context_set_state_callback(audio->context, NULL, NULL);
		pa_context_set_subscribe_callback(audio->context, NULL, NULL);
		pa_context_unref(audio->context);
		audio->context = NULL;
		audio->ready = false;
		audio->context_failed = false;
		clear_model_locked(audio);
		audio->retry_at_ms = now + 1000;
	}
	if (audio->context == NULL && now >= audio->retry_at_ms) {
		if (!connect_locked(audio)) {
			audio->retry_at_ms = now + 1000;
		}
	}
	pa_threaded_mainloop_unlock(audio->mainloop);
}

bool audio_snapshot(struct vlmx_audio *audio,
		struct vlmx_audio_snapshot *snapshot) {
	memset(snapshot, 0, sizeof(*snapshot));
	if (audio == NULL) {
		return false;
	}
	pa_threaded_mainloop_lock(audio->mainloop);
	bool ready = audio->ready && audio->context != NULL &&
		!audio->context_failed;
	snapshot->ready = ready;
	if (ready) {
		if (audio->has_sink) {
			snapshot->sink = audio->sink;
		}
		if (audio->has_source) {
			snapshot->source = audio->source;
		}
		if (audio->stream_count > 0) {
			snapshot->streams = malloc(audio->stream_count *
				sizeof(*snapshot->streams));
			if (snapshot->streams != NULL) {
				memcpy(snapshot->streams, audio->streams,
					audio->stream_count * sizeof(*snapshot->streams));
				snapshot->stream_count = audio->stream_count;
			}
		}
		if (audio->source_stream_count > 0) {
			snapshot->source_streams = malloc(
				audio->source_stream_count *
				sizeof(*snapshot->source_streams));
			if (snapshot->source_streams != NULL) {
				memcpy(snapshot->source_streams,
					audio->source_streams,
					audio->source_stream_count *
					sizeof(*snapshot->source_streams));
				snapshot->source_stream_count =
					audio->source_stream_count;
			}
		}
	}
	pa_threaded_mainloop_unlock(audio->mainloop);
	return true;
}

void audio_snapshot_free(struct vlmx_audio_snapshot *snapshot) {
	free(snapshot->streams);
	snapshot->streams = NULL;
	snapshot->stream_count = 0;
	free(snapshot->source_streams);
	snapshot->source_streams = NULL;
	snapshot->source_stream_count = 0;
}

void audio_set_volume(struct vlmx_audio *audio, enum vlmx_row_kind kind,
		uint32_t index, int percent) {
	if (audio == NULL) {
		return;
	}
	pa_threaded_mainloop_lock(audio->mainloop);
	if (audio->context == NULL || !audio->ready) {
		pa_threaded_mainloop_unlock(audio->mainloop);
		return;
	}
	pa_volume_t value = percent_to_volume(percent);
	pa_cvolume volume;
	if (kind == VL_ROW_SINK && audio->has_sink &&
			audio->sink.index == index) {
		int channels = audio->sink.channels > 0 ? audio->sink.channels : 1;
		pa_cvolume_set(&volume, channels, value);
		pa_context_set_sink_volume_by_index(audio->context, index, &volume,
			NULL, NULL);
	} else if (kind == VL_ROW_SOURCE && audio->has_source &&
			audio->source.index == index) {
		int channels = audio->source.channels > 0 ?
			audio->source.channels : 1;
		pa_cvolume_set(&volume, channels, value);
		pa_context_set_source_volume_by_index(audio->context, index, &volume,
			NULL, NULL);
	} else if (kind == VL_ROW_STREAM) {
		struct vlmx_audio_stream *stream =
			find_stream_locked(audio, index);
		if (stream != NULL) {
			int channels = stream->channels > 0 ? stream->channels : 1;
			pa_cvolume_set(&volume, channels, value);
			pa_context_set_sink_input_volume(audio->context, index, &volume,
				NULL, NULL);
		}
	} else if (kind == VL_ROW_SOURCE_STREAM) {
		struct vlmx_audio_stream *stream =
			find_source_stream_locked(audio, index);
		if (stream != NULL) {
			int channels = stream->channels > 0 ? stream->channels : 1;
			pa_cvolume_set(&volume, channels, value);
			pa_context_set_source_output_volume(audio->context, index,
				&volume, NULL, NULL);
		}
	}
	pa_threaded_mainloop_unlock(audio->mainloop);
}

void audio_set_mute(struct vlmx_audio *audio, enum vlmx_row_kind kind,
		uint32_t index, bool mute) {
	if (audio == NULL) {
		return;
	}
	pa_threaded_mainloop_lock(audio->mainloop);
	if (audio->context == NULL || !audio->ready) {
		pa_threaded_mainloop_unlock(audio->mainloop);
		return;
	}
	if (kind == VL_ROW_SINK && audio->has_sink &&
			audio->sink.index == index) {
		pa_context_set_sink_mute_by_index(audio->context, index, mute,
			NULL, NULL);
	} else if (kind == VL_ROW_SOURCE && audio->has_source &&
			audio->source.index == index) {
		pa_context_set_source_mute_by_index(audio->context, index, mute,
			NULL, NULL);
	} else if (kind == VL_ROW_STREAM) {
		if (find_stream_locked(audio, index) != NULL) {
			pa_context_set_sink_input_mute(audio->context, index, mute,
				NULL, NULL);
		}
	} else if (kind == VL_ROW_SOURCE_STREAM) {
		if (find_source_stream_locked(audio, index) != NULL) {
			pa_context_set_source_output_mute(audio->context, index,
				mute, NULL, NULL);
		}
	}
	pa_threaded_mainloop_unlock(audio->mainloop);
}
