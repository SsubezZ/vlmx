#include <assert.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "vlmx.h"

static void pointer_handle_frame(void *data, struct wl_pointer *wl_pointer) {
}

static void pointer_handle_axis_source(void *data,
		struct wl_pointer *wl_pointer, uint32_t axis_source) {
}

static void pointer_handle_axis_stop(void *data, struct wl_pointer *wl_pointer,
		uint32_t time, uint32_t axis) {
}

static void pointer_handle_axis_discrete(void *data,
		struct wl_pointer *wl_pointer, uint32_t axis, int32_t discrete) {
}

static void keyboard_handle_keymap(void *data, struct wl_keyboard *wl_keyboard,
		uint32_t format, int32_t fd, uint32_t size) {
	if (fd >= 0) {
		close(fd);
	}
}

static void keyboard_handle_enter(void *data, struct wl_keyboard *wl_keyboard,
		uint32_t serial, struct wl_surface *surface, struct wl_array *keys) {
}

static void keyboard_handle_leave(void *data, struct wl_keyboard *wl_keyboard,
		uint32_t serial, struct wl_surface *surface) {
	struct vlmx_seat *seat = data;
	state_repeat_stop(seat->state);
}

static void keyboard_handle_repeat_info(void *data,
		struct wl_keyboard *wl_keyboard, int32_t rate, int32_t delay) {
	struct vlmx_seat *seat = data;
	state_set_repeat_info(seat->state, rate, delay);
}

static int surface_scale(struct vlmx_surface *surface) {
	if (surface->surface_output != NULL &&
			surface->surface_output->scale > 0) {
		return surface->surface_output->scale;
	}
	if (surface->layer_output != NULL &&
			surface->layer_output->scale > 0) {
		return surface->layer_output->scale;
	}
	return 1;
}

// --- Outputs ---------------------------------------------------------------

static void output_handle_geometry(void *data, struct wl_output *wl_output,
		int32_t x, int32_t y, int32_t phy_width, int32_t phy_height,
		int32_t subpixel, const char *make, const char *model,
		int32_t transform) {
}

static void output_handle_mode(void *data, struct wl_output *wl_output,
		uint32_t flags, int32_t width, int32_t height, int32_t refresh) {
	struct vlmx_output *output = data;
	if (flags & WL_OUTPUT_MODE_CURRENT) {
		output->width = width;
		output->height = height;
	}
}

static void output_handle_done(void *data, struct wl_output *wl_output) {
}

static void output_handle_scale(void *data, struct wl_output *wl_output,
		int32_t factor) {
	struct vlmx_output *output = data;
	output->scale = factor;
	struct vlmx_state *state = output->state;
	if (state->panel != NULL &&
			(state->panel->surface_output == output ||
			 state->panel->layer_output == output)) {
		surface_mark_dirty(state->panel);
	}
	if (state->backdrop != NULL &&
			(state->backdrop->surface_output == output ||
			 state->backdrop->layer_output == output)) {
		surface_mark_dirty(state->backdrop);
	}
}

static void output_handle_name(void *data, struct wl_output *wl_output,
		const char *name) {
	struct vlmx_output *output = data;
	free(output->name);
	output->name = strdup(name);
}

static void output_handle_description(void *data,
		struct wl_output *wl_output, const char *description) {
}

static const struct wl_output_listener output_listener = {
	.geometry = output_handle_geometry,
	.mode = output_handle_mode,
	.done = output_handle_done,
	.scale = output_handle_scale,
	.name = output_handle_name,
	.description = output_handle_description,
};

static void create_output(struct vlmx_state *state,
		struct wl_output *wl_output, uint32_t global_name) {
	struct vlmx_output *output = calloc(1, sizeof(*output));
	if (output == NULL) {
		fprintf(stderr, "vlmx: allocation failed\n");
		return;
	}
	output->state = state;
	output->global_name = global_name;
	output->wl_output = wl_output;
	output->scale = 1;
	wl_list_insert(&state->outputs, &output->link);
	wl_output_set_user_data(wl_output, output);
	wl_output_add_listener(wl_output, &output_listener, output);
}

static void destroy_output(struct vlmx_output *output) {
	struct vlmx_state *state = output->state;
	if (state->panel != NULL) {
		if (state->panel->surface_output == output) {
			state->panel->surface_output = NULL;
		}
		if (state->panel->layer_output == output) {
			state->panel->layer_output = NULL;
		}
	}
	if (state->backdrop != NULL) {
		if (state->backdrop->surface_output == output) {
			state->backdrop->surface_output = NULL;
		}
		if (state->backdrop->layer_output == output) {
			state->backdrop->layer_output = NULL;
		}
	}
	wl_list_remove(&output->link);
	if (wl_output_get_version(output->wl_output) >=
			WL_OUTPUT_RELEASE_SINCE_VERSION) {
		wl_output_release(output->wl_output);
	} else {
		wl_output_destroy(output->wl_output);
	}
	free(output->name);
	free(output);
}

struct vlmx_output *wayland_configured_output(struct vlmx_state *state) {
	const char *name = state->config.output;
	if (name == NULL || name[0] == '\0') {
		return NULL;
	}
	struct vlmx_output *output;
	wl_list_for_each(output, &state->outputs, link) {
		if (output->name != NULL && strcmp(output->name, name) == 0) {
			return output;
		}
	}
	return NULL;
}

// --- Surfaces --------------------------------------------------------------

static struct vlmx_surface *surface_from_wl(struct vlmx_state *state,
		struct wl_surface *wl_surface) {
	if (state->panel != NULL && state->panel->wl_surface == wl_surface) {
		return state->panel;
	}
	if (state->backdrop != NULL &&
			state->backdrop->wl_surface == wl_surface) {
		return state->backdrop;
	}
	return NULL;
}

static void surface_handle_enter(void *data, struct wl_surface *wl_surface,
		struct wl_output *wl_output) {
	struct vlmx_surface *surface = data;
	surface->surface_output = wl_output_get_user_data(wl_output);
	surface_mark_dirty(surface);
}

static void surface_handle_leave(void *data, struct wl_surface *wl_surface,
		struct wl_output *wl_output) {
	struct vlmx_surface *surface = data;
	surface->surface_output = NULL;
}

static const struct wl_surface_listener surface_listener = {
	.enter = surface_handle_enter,
	.leave = surface_handle_leave,
};

static void frame_handle_done(void *data, struct wl_callback *callback,
		uint32_t time) {
	struct vlmx_surface *surface = data;
	wl_callback_destroy(callback);
	surface->frame_callback = NULL;
	if (surface->dirty) {
		surface_send_frame(surface);
	}
}

static const struct wl_callback_listener frame_listener = {
	.done = frame_handle_done,
};

static void schedule_frame_and_commit(struct vlmx_surface *surface) {
	if (surface->wl_surface == NULL) {
		return;
	}
	if (surface->frame_callback == NULL) {
		surface->frame_callback = wl_surface_frame(surface->wl_surface);
		wl_callback_add_listener(surface->frame_callback, &frame_listener,
			surface);
	}
	wl_surface_commit(surface->wl_surface);
}

void surface_mark_dirty(struct vlmx_surface *surface) {
	if (surface == NULL || surface->wl_surface == NULL) {
		return;
	}
	if (surface->dirty) {
		return;
	}
	surface->dirty = true;
	if (!surface->configured) {
		return;
	}
	if (surface->frame_callback == NULL) {
		schedule_frame_and_commit(surface);
	}
}

void surface_send_frame(struct vlmx_surface *surface) {
	if (surface == NULL || surface->wl_surface == NULL ||
			!surface->configured) {
		return;
	}
	struct vlmx_state *state = surface->state;
	int scale = surface_scale(surface);
	if (scale < 1) {
		scale = 1;
	}
	uint32_t width = (uint32_t)surface->width * (uint32_t)scale;
	uint32_t height = (uint32_t)surface->height * (uint32_t)scale;
	if (width == 0 || height == 0) {
		return;
	}
	// The backdrop only needs to cover the output for input; a 1x1 buffer
	// stretched over the surface avoids allocating a full-screen image.
	bool tiny_backdrop = surface->kind == VL_SURFACE_BACKDROP &&
		surface->viewport != NULL;
	uint32_t buffer_w = tiny_backdrop ? 1 : width;
	uint32_t buffer_h = tiny_backdrop ? 1 : height;
	struct vlmx_pool_buffer *buffer = vlmx_get_next_buffer(state->shm,
		surface->buffers, buffer_w, buffer_h);
	if (buffer == NULL) {
		surface->dirty = true;
		schedule_frame_and_commit(surface);
		return;
	}
	surface->current_buffer = buffer;
	if (tiny_backdrop) {
		wp_viewport_set_destination(surface->viewport,
			surface->width, surface->height);
	}
	if (surface->kind == VL_SURFACE_PANEL) {
		render_panel(surface);
	} else {
		render_backdrop(surface);
	}
	surface->dirty = false;
	wl_surface_set_buffer_scale(surface->wl_surface, scale);
	wl_surface_damage_buffer(surface->wl_surface, 0, 0, INT32_MAX,
		INT32_MAX);
	wl_surface_attach(surface->wl_surface, buffer->buffer, 0, 0);
	buffer->busy = true;
	schedule_frame_and_commit(surface);
}

static void layer_surface_handle_configure(void *data,
		struct zwlr_layer_surface_v1 *layer_surface, uint32_t serial,
		uint32_t width, uint32_t height) {
	struct vlmx_surface *surface = data;
	zwlr_layer_surface_v1_ack_configure(layer_surface, serial);
	surface->configured = true;
	surface->width = (int32_t)(width != 0 ? width :
		(uint32_t)surface->requested_width);
	surface->height = (int32_t)(height != 0 ? height :
		(uint32_t)surface->requested_height);
	surface->dirty = true;
	surface_send_frame(surface);
}

static void layer_surface_handle_closed(void *data,
		struct zwlr_layer_surface_v1 *layer_surface) {
	struct vlmx_surface *surface = data;
	state_request_exit(surface->state);
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
	.configure = layer_surface_handle_configure,
	.closed = layer_surface_handle_closed,
};

void surface_destroy(struct vlmx_surface *surface) {
	if (surface == NULL) {
		return;
	}
	struct vlmx_state *state = surface->state;
	if (state->panel == surface) {
		state->panel = NULL;
	}
	if (state->backdrop == surface) {
		state->backdrop = NULL;
	}
	struct vlmx_seat *seat;
	wl_list_for_each(seat, &state->seats, link) {
		if (seat->pointer.surface == surface) {
			seat->pointer.surface = NULL;
			seat->pointer.cursor_set = false;
		}
	}
	if (surface->frame_callback != NULL) {
		wl_callback_destroy(surface->frame_callback);
		surface->frame_callback = NULL;
	}
	if (surface->viewport != NULL) {
		wp_viewport_destroy(surface->viewport);
		surface->viewport = NULL;
	}
	if (surface->layer_surface != NULL) {
		zwlr_layer_surface_v1_destroy(surface->layer_surface);
		surface->layer_surface = NULL;
	}
	if (surface->wl_surface != NULL) {
		wl_surface_destroy(surface->wl_surface);
		surface->wl_surface = NULL;
	}
	vlmx_finish_buffer(&surface->buffers[0]);
	vlmx_finish_buffer(&surface->buffers[1]);
	free(surface);
}

void surface_create_panel(struct vlmx_state *state) {
	struct vlmx_surface *surface = calloc(1, sizeof(*surface));
	if (surface == NULL) {
		fprintf(stderr, "vlmx: allocation failed\n");
		return;
	}
	surface->state = state;
	surface->kind = VL_SURFACE_PANEL;

	int natural_w = 0, natural_h = 0;
	measure_panel(state, &natural_w, &natural_h);
	int req_w = state->config.width > natural_w ?
		state->config.width : natural_w;
	int req_h = natural_h;
	if (state->config.max_height > 0 &&
			req_h > state->config.max_height) {
		req_h = state->config.max_height;
	}
	if (req_w < 1) req_w = 1;
	if (req_h < 1) req_h = 1;
	surface->requested_width = req_w;
	surface->requested_height = req_h;
	surface->layer_output = wayland_configured_output(state);

	surface->wl_surface = wl_compositor_create_surface(state->compositor);
	wl_surface_add_listener(surface->wl_surface, &surface_listener, surface);
	surface->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
		state->layer_shell, surface->wl_surface,
		surface->layer_output != NULL ?
			surface->layer_output->wl_output : NULL,
		state->config.layer, "vlmx");
	zwlr_layer_surface_v1_add_listener(surface->layer_surface,
		&layer_surface_listener, surface);
	zwlr_layer_surface_v1_set_size(surface->layer_surface, req_w, req_h);
	zwlr_layer_surface_v1_set_anchor(surface->layer_surface,
		state->config.anchor);
	zwlr_layer_surface_v1_set_exclusive_zone(surface->layer_surface, 0);
	zwlr_layer_surface_v1_set_margin(surface->layer_surface,
		state->config.margin.top, state->config.margin.right,
		state->config.margin.bottom, state->config.margin.left);
	// keyboard_interactivity: 1 = exclusive.
	zwlr_layer_surface_v1_set_keyboard_interactivity(
		surface->layer_surface, 1);
	state->panel = surface;
	wl_surface_commit(surface->wl_surface);
}

void surface_create_backdrop(struct vlmx_state *state) {
	struct vlmx_surface *surface = calloc(1, sizeof(*surface));
	if (surface == NULL) {
		fprintf(stderr, "vlmx: allocation failed\n");
		return;
	}
	surface->state = state;
	surface->kind = VL_SURFACE_BACKDROP;
	surface->layer_output = wayland_configured_output(state);

	surface->wl_surface = wl_compositor_create_surface(state->compositor);
	wl_surface_add_listener(surface->wl_surface, &surface_listener, surface);
	if (state->viewporter != NULL) {
		surface->viewport = wp_viewporter_get_viewport(
			state->viewporter, surface->wl_surface);
	}
	surface->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
		state->layer_shell, surface->wl_surface,
		surface->layer_output != NULL ?
			surface->layer_output->wl_output : NULL,
		state->config.layer, "vlmx-backdrop");
	zwlr_layer_surface_v1_add_listener(surface->layer_surface,
		&layer_surface_listener, surface);
	zwlr_layer_surface_v1_set_size(surface->layer_surface, 0, 0);
	zwlr_layer_surface_v1_set_anchor(surface->layer_surface,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_exclusive_zone(surface->layer_surface, 0);
	zwlr_layer_surface_v1_set_margin(surface->layer_surface, 0, 0, 0, 0);
	// keyboard_interactivity: 0 = none.
	zwlr_layer_surface_v1_set_keyboard_interactivity(surface->layer_surface,
		0);
	state->backdrop = surface;
	wl_surface_commit(surface->wl_surface);
}

// --- Pointer and keyboard --------------------------------------------------

static void set_cursor_shape(struct vlmx_seat *seat, uint32_t serial,
		bool pointer) {
	struct vlmx_state *state = seat->state;
	if (seat->pointer.wl_pointer == NULL ||
			state->cursor_shape_manager == NULL) {
		return;
	}
	if (seat->pointer.cursor_set && seat->pointer.cursor_pointer == pointer) {
		return;
	}
	struct wp_cursor_shape_device_v1 *device =
		wp_cursor_shape_manager_v1_get_pointer(state->cursor_shape_manager,
			seat->pointer.wl_pointer);
	if (device == NULL) {
		return;
	}
	enum wp_cursor_shape_device_v1_shape shape = pointer ?
		WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER :
		WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
	wp_cursor_shape_device_v1_set_shape(device, serial, shape);
	wp_cursor_shape_device_v1_destroy(device);
	seat->pointer.cursor_set = true;
	seat->pointer.cursor_pointer = pointer;
}

static void ensure_panel_layout(struct vlmx_state *state) {
	if (state->panel == NULL || !state->panel->configured) {
		return;
	}
	layout_rows(state, state->scratch_pango, state->panel->width,
		state->panel->height);
}

static bool key_for_row(const struct vlmx_row *row, struct vlmx_key *key) {
	if (row->kind == VL_ROW_MESSAGE || row->held) {
		*key = vlmx_key_none();
		return false;
	}
	*key = (struct vlmx_key){.kind = row->kind, .index = row->index,
		.valid = true};
	return true;
}

static bool find_row_for_key(struct vlmx_state *state, struct vlmx_key key,
		size_t *out_idx) {
	if (!key.valid) {
		return false;
	}
	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_key row_key;
		if (key_for_row(&state->rows[i], &row_key) &&
				vlmx_key_eq(row_key, key)) {
			if (out_idx != NULL) {
				*out_idx = i;
			}
			return true;
		}
	}
	return false;
}

static bool pointer_on_bar(const struct vlmx_row *row, double x) {
	return x >= row->bar_x && x < row->bar_x + row->bar_w;
}

static bool key_same(struct vlmx_key a, struct vlmx_key b) {
	if (a.valid != b.valid) {
		return false;
	}
	if (!a.valid) {
		return true;
	}
	return a.kind == b.kind && a.index == b.index;
}

static void update_hover(struct vlmx_seat *seat, bool apply_hover) {
	struct vlmx_state *state = seat->state;
	struct vlmx_key new_hover = vlmx_key_none();
	struct vlmx_key new_media_hover = vlmx_key_none();
	int new_media_button = -1;
	bool pointer_cursor = false;

	if (state->visible && state->panel != NULL &&
			seat->pointer.surface == state->panel &&
			state->panel->configured) {
		ensure_panel_layout(state);
		if (media_button_at(state, seat->pointer.x, seat->pointer.y,
				&new_media_hover, &new_media_button)) {
			pointer_cursor = true;
			new_hover = new_media_hover;
		} else {
			size_t idx;
			if (row_at(state, seat->pointer.x, seat->pointer.y,
					&idx)) {
				if (key_for_row(&state->rows[idx], &new_hover)) {
					pointer_cursor = true;
				}
			}
		}
	}
	if (apply_hover) {
		bool dirty = false;
		if (new_media_button != state->media_hovered_button ||
				!key_same(new_media_hover, state->media_hovered)) {
			state->media_hovered = new_media_hover;
			state->media_hovered_button = new_media_button;
			dirty = true;
		}
		if (!key_same(new_hover, state->hovered)) {
			state->hovered = new_hover;
			dirty = true;
		}
		if (dirty) {
			state_mark_panel_dirty(state);
		}
	}
	set_cursor_shape(seat, seat->pointer.serial, pointer_cursor);
}

static void apply_drag(struct vlmx_state *state, struct vlmx_seat *seat) {
	if (state->panel == NULL || !state->panel->configured) {
		return;
	}
	ensure_panel_layout(state);
	size_t idx;
	if (!find_row_for_key(state, state->drag_key, &idx)) {
		state->dragging = false;
		state->drag_key = vlmx_key_none();
		return;
	}
	struct vlmx_row *row = &state->rows[idx];
	int border_n = config_bar_border_size(&state->config);
	double inner_x = row->bar_x + border_n;
	double inner_w = row->bar_w - 2.0 * border_n;
	if (inner_w <= 0) {
		return;
	}
	double fraction = (seat->pointer.x - inner_x) / inner_w;
	if (fraction < 0) fraction = 0;
	if (fraction > 1) fraction = 1;
	int max_drag = config_max_volume_for_kind(&state->config, row->kind);
	if (max_drag < 1) {
		max_drag = 1;
	}
	int volume = (int)lround(fraction * max_drag);
	state_set_row_volume(state, idx, volume);
}

static void pointer_handle_enter(void *data, struct wl_pointer *wl_pointer,
		uint32_t serial, struct wl_surface *wl_surface,
		wl_fixed_t surface_x, wl_fixed_t surface_y) {
	struct vlmx_seat *seat = data;
	seat->pointer.x = wl_fixed_to_int(surface_x);
	seat->pointer.y = wl_fixed_to_int(surface_y);
	seat->pointer.serial = serial;
	seat->pointer.surface = surface_from_wl(seat->state, wl_surface);
	seat->pointer.cursor_set = false;
	update_hover(seat, false);
}

static void pointer_handle_leave(void *data, struct wl_pointer *wl_pointer,
		uint32_t serial, struct wl_surface *wl_surface) {
	struct vlmx_seat *seat = data;
	struct vlmx_state *state = seat->state;
	seat->pointer.serial = serial;
	seat->pointer.surface = NULL;
	bool dirty = false;
	if (state->hovered.valid) {
		state->hovered = vlmx_key_none();
		dirty = true;
	}
	if (state->media_hovered.valid || state->media_hovered_button >= 0) {
		state->media_hovered = vlmx_key_none();
		state->media_hovered_button = -1;
		dirty = true;
	}
	if (dirty) {
		state_mark_panel_dirty(state);
	}
	set_cursor_shape(seat, serial, false);
}

static void pointer_handle_motion(void *data, struct wl_pointer *wl_pointer,
		uint32_t time, wl_fixed_t surface_x, wl_fixed_t surface_y) {
	struct vlmx_seat *seat = data;
	struct vlmx_state *state = seat->state;
	seat->pointer.x = wl_fixed_to_int(surface_x);
	seat->pointer.y = wl_fixed_to_int(surface_y);
	if (state->dragging && seat->pointer.surface == state->panel) {
		apply_drag(state, seat);
		set_cursor_shape(seat, seat->pointer.serial, true);
		return;
	}
	update_hover(seat, true);
}

static void pointer_handle_button(void *data, struct wl_pointer *wl_pointer,
		uint32_t serial, uint32_t time, uint32_t button,
		uint32_t button_state) {
	struct vlmx_seat *seat = data;
	struct vlmx_state *state = seat->state;
	seat->pointer.serial = serial;
	if (!state->visible) {
		return;
	}

	if (button_state == WL_POINTER_BUTTON_STATE_PRESSED) {
		if (seat->pointer.surface == state->panel &&
				state->panel != NULL && state->panel->configured) {
			state->selection_touched = true;
			ensure_panel_layout(state);
			struct vlmx_key media_key;
			int media_button;
			if (media_button_at(state, seat->pointer.x,
					seat->pointer.y, &media_key, &media_button)) {
				if (button == BTN_LEFT) {
					state->media_pressed = media_key;
					state->media_pressed_button = media_button;
					state->press_mute_key =
						vlmx_key_none();
					state_mark_panel_dirty(state);
				}
				return;
			}
			size_t idx;
			if (row_at(state, seat->pointer.x, seat->pointer.y, &idx)) {
				struct vlmx_row *row = &state->rows[idx];
				struct vlmx_key key;
				if (!key_for_row(row, &key)) {
					return;
				}
				state->selected = key;
				if (button == BTN_LEFT) {
					if (pointer_on_bar(row, seat->pointer.x)) {
						state->dragging = true;
						state->drag_key = key;
						state->press_mute_key =
							vlmx_key_none();
						apply_drag(state, seat);
					} else {
						state->press_mute_key = key;
						state_mark_panel_dirty(state);
					}
				} else if (button == BTN_MIDDLE) {
					state_toggle_row_mute(state, idx);
				}
			}
		}
		return;
	}

	if (button_state != WL_POINTER_BUTTON_STATE_RELEASED) {
		return;
	}

	if (button == BTN_LEFT) {
		if (state->media_pressed.valid) {
			struct vlmx_key pressed = state->media_pressed;
			int pressed_button = state->media_pressed_button;
			state->media_pressed = vlmx_key_none();
			state->media_pressed_button = -1;
			bool same = false;
			if (seat->pointer.surface == state->panel &&
					state->panel != NULL &&
					state->panel->configured) {
				ensure_panel_layout(state);
				struct vlmx_key under_key;
				int under_button;
				if (media_button_at(state, seat->pointer.x,
						seat->pointer.y, &under_key,
						&under_button) &&
						under_button == pressed_button &&
						vlmx_key_eq(under_key, pressed)) {
					same = true;
				}
			}
			if (same) {
				state_media_command(state, pressed,
					(enum vlmx_media_button)pressed_button);
			}
			state_mark_panel_dirty(state);
			update_hover(seat, true);
			return;
		}
		if (state->dragging) {
			state->dragging = false;
			state->drag_key = vlmx_key_none();
			update_hover(seat, true);
		} else if (state->press_mute_key.valid) {
			struct vlmx_key key = state->press_mute_key;
			state->press_mute_key = vlmx_key_none();
			if (seat->pointer.surface == state->panel &&
					state->panel != NULL &&
					state->panel->configured) {
				ensure_panel_layout(state);
				size_t under;
				if (row_at(state, seat->pointer.x,
						seat->pointer.y, &under)) {
					struct vlmx_key under_key;
					struct vlmx_row *under_row =
						&state->rows[under];
					if (key_for_row(under_row, &under_key) &&
							vlmx_key_eq(under_key, key) &&
							!pointer_on_bar(under_row,
								seat->pointer.x)) {
						state_toggle_row_mute(state, under);
					}
				}
			}
		}
		if (seat->pointer.surface == state->backdrop &&
				state->config.close_on_click_outside) {
			state_request_exit(state);
			return;
		}
		update_hover(seat, true);
	}
}

static void pointer_handle_axis(void *data, struct wl_pointer *wl_pointer,
		uint32_t time, uint32_t axis, wl_fixed_t value) {
	struct vlmx_seat *seat = data;
	struct vlmx_state *state = seat->state;
	if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL || !state->visible ||
			seat->pointer.surface != state->panel ||
			state->panel == NULL || !state->panel->configured) {
		return;
	}
	ensure_panel_layout(state);
	double lines = wl_fixed_to_double(value) / 10.0;

	size_t idx;
	if (state->config.wheel_adjusts_volume &&
			row_at(state, seat->pointer.x, seat->pointer.y, &idx) &&
			state->rows[idx].kind != VL_ROW_MESSAGE) {
		state->selection_touched = true;
		// A typical wheel notch reports 1.5 lines. Accumulate fractional
		// values (touchpads) until a full notch is reached.
		const double notch_lines = 1.5;
		state->volume_accum += -lines;
		if (fabs(state->volume_accum) >= notch_lines) {
			int steps = (int)(state->volume_accum / notch_lines);
			if (steps != 0) {
				state->volume_accum -= steps * notch_lines;
				state_adjust_row_volume(state, idx,
					steps * state->config.volume_step);
			}
		}
		return;
	}

	state->scroll_accum += lines * state->config.scroll_step;
	int amount = (int)state->scroll_accum;
	state->scroll_accum -= amount;
	if (amount != 0) {
		state_scroll(state, amount);
	}
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_handle_enter,
	.leave = pointer_handle_leave,
	.motion = pointer_handle_motion,
	.button = pointer_handle_button,
	.axis = pointer_handle_axis,
	.frame = pointer_handle_frame,
	.axis_source = pointer_handle_axis_source,
	.axis_stop = pointer_handle_axis_stop,
	.axis_discrete = pointer_handle_axis_discrete,
};

// wl_keyboard modifiers: the first bit is Shift.
#define VLMX_MOD_SHIFT 1

static void keyboard_handle_key(void *data, struct wl_keyboard *wl_keyboard,
		uint32_t serial, uint32_t time, uint32_t key,
		uint32_t key_state) {
	struct vlmx_seat *seat = data;
	if (key_state != WL_KEYBOARD_KEY_STATE_PRESSED &&
			key_state != WL_KEYBOARD_KEY_STATE_RELEASED) {
		return;
	}
	bool shift = (seat->keyboard.mods_depressed & VLMX_MOD_SHIFT) != 0;
	state_handle_key(seat->state, key,
		key_state == WL_KEYBOARD_KEY_STATE_PRESSED, shift);
}

static void keyboard_handle_modifiers(void *data,
		struct wl_keyboard *wl_keyboard, uint32_t serial,
		uint32_t mods_depressed, uint32_t mods_latched,
		uint32_t mods_locked, uint32_t group) {
	struct vlmx_seat *seat = data;
	seat->keyboard.mods_depressed = mods_depressed;
}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = keyboard_handle_keymap,
	.enter = keyboard_handle_enter,
	.leave = keyboard_handle_leave,
	.key = keyboard_handle_key,
	.modifiers = keyboard_handle_modifiers,
	.repeat_info = keyboard_handle_repeat_info,
};

static void release_pointer(struct wl_pointer *pointer);
static void release_keyboard(struct wl_keyboard *keyboard);

static void seat_handle_capabilities(void *data, struct wl_seat *wl_seat,
		uint32_t capabilities) {
	struct vlmx_seat *seat = data;
	if (seat->pointer.wl_pointer != NULL) {
		release_pointer(seat->pointer.wl_pointer);
		seat->pointer.wl_pointer = NULL;
	}
	if (capabilities & WL_SEAT_CAPABILITY_POINTER) {
		seat->pointer.wl_pointer = wl_seat_get_pointer(wl_seat);
		wl_pointer_add_listener(seat->pointer.wl_pointer,
			&pointer_listener, seat);
		seat->pointer.cursor_set = false;
	}
	if (seat->keyboard.wl_keyboard != NULL) {
		release_keyboard(seat->keyboard.wl_keyboard);
		seat->keyboard.wl_keyboard = NULL;
	}
	if (capabilities & WL_SEAT_CAPABILITY_KEYBOARD) {
		seat->keyboard.wl_keyboard = wl_seat_get_keyboard(wl_seat);
		wl_keyboard_add_listener(seat->keyboard.wl_keyboard,
			&keyboard_listener, seat);
	}
}

static void seat_handle_name(void *data, struct wl_seat *wl_seat,
		const char *name) {
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_handle_capabilities,
	.name = seat_handle_name,
};

static void create_seat(struct vlmx_state *state, struct wl_seat *wl_seat) {
	struct vlmx_seat *seat = calloc(1, sizeof(*seat));
	if (seat == NULL) {
		fprintf(stderr, "vlmx: allocation failed\n");
		return;
	}
	seat->state = state;
	seat->wl_seat = wl_seat;
	wl_list_insert(&state->seats, &seat->link);
	wl_seat_add_listener(wl_seat, &seat_listener, seat);
}

static void release_pointer(struct wl_pointer *pointer) {
	if (pointer == NULL) {
		return;
	}
	if (wl_pointer_get_version(pointer) >= WL_POINTER_RELEASE_SINCE_VERSION) {
		wl_pointer_release(pointer);
	} else {
		wl_pointer_destroy(pointer);
	}
}

static void release_keyboard(struct wl_keyboard *keyboard) {
	if (keyboard == NULL) {
		return;
	}
	if (wl_keyboard_get_version(keyboard) >=
			WL_KEYBOARD_RELEASE_SINCE_VERSION) {
		wl_keyboard_release(keyboard);
	} else {
		wl_keyboard_destroy(keyboard);
	}
}

static void destroy_seat(struct vlmx_seat *seat) {
	wl_list_remove(&seat->link);
	release_pointer(seat->pointer.wl_pointer);
	release_keyboard(seat->keyboard.wl_keyboard);
	if (wl_seat_get_version(seat->wl_seat) >= WL_SEAT_RELEASE_SINCE_VERSION) {
		wl_seat_release(seat->wl_seat);
	} else {
		wl_seat_destroy(seat->wl_seat);
	}
	free(seat);
}

// --- Registry --------------------------------------------------------------

static void handle_global(void *data, struct wl_registry *registry,
		uint32_t name, const char *interface, uint32_t version) {
	struct vlmx_state *state = data;
	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		uint32_t v = version < 4 ? version : 4;
		state->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, v);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		state->shm = wl_registry_bind(registry, name,
			&wl_shm_interface, 1);
	} else if (strcmp(interface, wp_viewporter_interface.name) == 0) {
		state->viewporter = wl_registry_bind(registry, name,
			&wp_viewporter_interface, 1);
	} else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
		uint32_t v = version < 1 ? version : 1;
		state->layer_shell = wl_registry_bind(registry, name,
			&zwlr_layer_shell_v1_interface, v);
	} else if (strcmp(interface, wl_seat_interface.name) == 0) {
		uint32_t v = version < 5 ? version : 5;
		struct wl_seat *seat = wl_registry_bind(registry, name,
			&wl_seat_interface, v);
		create_seat(state, seat);
	} else if (strcmp(interface, wl_output_interface.name) == 0) {
		uint32_t v = version < 4 ? version : 4;
		struct wl_output *output = wl_registry_bind(registry, name,
			&wl_output_interface, v);
		create_output(state, output, name);
	} else if (strcmp(interface,
			wp_cursor_shape_manager_v1_interface.name) == 0) {
		uint32_t v = version < 1 ? version : 1;
		state->cursor_shape_manager = wl_registry_bind(registry, name,
			&wp_cursor_shape_manager_v1_interface, v);
	}
}

static void handle_global_remove(void *data, struct wl_registry *registry,
		uint32_t name) {
	struct vlmx_state *state = data;
	struct vlmx_output *output, *tmp;
	wl_list_for_each_safe(output, tmp, &state->outputs, link) {
		if (output->global_name == name) {
			destroy_output(output);
			break;
		}
	}
}

static const struct wl_registry_listener registry_listener = {
	.global = handle_global,
	.global_remove = handle_global_remove,
};

bool wayland_init(struct vlmx_state *state) {
	state->display = wl_display_connect(NULL);
	if (state->display == NULL) {
		fprintf(stderr, "vlmx: failed to connect to Wayland display\n");
		return false;
	}
	state->registry = wl_display_get_registry(state->display);
	wl_registry_add_listener(state->registry, &registry_listener, state);

	if (wl_display_roundtrip(state->display) < 0) {
		fprintf(stderr, "vlmx: wl_display_roundtrip() failed\n");
		return false;
	}
	if (state->compositor == NULL) {
		fprintf(stderr, "vlmx: compositor doesn't support wl_compositor\n");
		return false;
	}
	if (state->shm == NULL) {
		fprintf(stderr, "vlmx: compositor doesn't support wl_shm\n");
		return false;
	}
	if (state->layer_shell == NULL) {
		fprintf(stderr,
			"vlmx: compositor doesn't support zwlr_layer_shell_v1\n");
		return false;
	}
	// Second roundtrip to receive output metadata.
	if (wl_display_roundtrip(state->display) < 0) {
		fprintf(stderr, "vlmx: wl_display_roundtrip() failed\n");
		return false;
	}
	return true;
}

void wayland_finish(struct vlmx_state *state) {
	if (state->display == NULL) {
		return;
	}
	struct vlmx_seat *seat, *seat_tmp;
	wl_list_for_each_safe(seat, seat_tmp, &state->seats, link) {
		destroy_seat(seat);
	}
	struct vlmx_output *output, *output_tmp;
	wl_list_for_each_safe(output, output_tmp, &state->outputs, link) {
		destroy_output(output);
	}
	if (state->viewporter != NULL) {
		wp_viewporter_destroy(state->viewporter);
		state->viewporter = NULL;
	}
	if (state->cursor_shape_manager != NULL) {
		wp_cursor_shape_manager_v1_destroy(state->cursor_shape_manager);
		state->cursor_shape_manager = NULL;
	}
	if (state->layer_shell != NULL) {
		zwlr_layer_shell_v1_destroy(state->layer_shell);
		state->layer_shell = NULL;
	}
	if (state->compositor != NULL) {
		wl_compositor_destroy(state->compositor);
		state->compositor = NULL;
	}
	if (state->shm != NULL) {
		wl_shm_destroy(state->shm);
		state->shm = NULL;
	}
	if (state->registry != NULL) {
		wl_registry_destroy(state->registry);
		state->registry = NULL;
	}
	wl_display_disconnect(state->display);
	state->display = NULL;
}
