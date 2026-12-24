#ifndef VLMX_H
#define VLMX_H

#include <pango/pangocairo.h>
#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>

#include "config.h"
#include "pool-buffer.h"
#include "types.h"

#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "cursor-shape-v1-client-protocol.h"
#include "viewporter-client-protocol.h"

#define VLMX_MAX_OVERRIDES 64
#define VLMX_OVERRIDE_TTL_MS 600
#define VLMX_LABEL_SCROLL_STEP_MS 50
#define VLMX_LABEL_SCROLL_STEP_PX 3
#define VLMX_LABEL_SCROLL_START_HOLD 10
#define VLMX_LABEL_SCROLL_END_HOLD 20

enum vlmx_command_action {
	VL_COMMAND_NONE,
	VL_COMMAND_VOLUME_UP,
	VL_COMMAND_VOLUME_DOWN,
	VL_COMMAND_MUTE_TOGGLE,
	VL_COMMAND_MUTE_ON,
	VL_COMMAND_MUTE_OFF,
};

struct vlmx_command {
	enum vlmx_command_action action;
	enum vlmx_row_kind kind;
	int amount;
};

struct vlmx_state;
struct vlmx_audio;
struct vlmx_media;
struct vlmx_output;
struct vlmx_seat;

enum vlmx_surface_kind {
	VL_SURFACE_PANEL,
	VL_SURFACE_BACKDROP,
};

struct vlmx_surface {
	struct vlmx_state *state;
	enum vlmx_surface_kind kind;

	struct wl_surface *wl_surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	struct wp_viewport *viewport;
	struct wl_callback *frame_callback;

	struct vlmx_pool_buffer buffers[2];
	struct vlmx_pool_buffer *current_buffer;

	bool configured;
	bool dirty;
	int32_t width;
	int32_t height;
	int32_t requested_width;
	int32_t requested_height;

	struct vlmx_output *layer_output;
	struct vlmx_output *surface_output;
};

struct vlmx_output {
	struct vlmx_state *state;
	uint32_t global_name;
	struct wl_output *wl_output;
	struct wl_list link;

	char *name;
	int32_t scale;
};

struct vlmx_seat {
	struct vlmx_state *state;
	struct wl_seat *wl_seat;
	struct wl_list link;

	struct {
		struct wl_pointer *wl_pointer;
		int32_t x;
		int32_t y;
		uint32_t serial;
		struct vlmx_surface *surface;
		bool cursor_set;
		bool cursor_pointer;
	} pointer;

	struct {
		struct wl_keyboard *wl_keyboard;
		uint32_t mods_depressed;
	} keyboard;
};

struct vlmx_row {
	enum vlmx_row_kind kind;
	uint32_t index;
	uint32_t group_id;
	uint32_t container_id;
	size_t child_count;
	bool media_controls;
	char label[VL_MAX_LABEL];
	struct vlmx_media_target media_target;
	int volume;
	bool mute;
	bool held; // Stream is held (temporarily kept after removal)

	// Geometry in logical surface coordinates, filled by layout_rows().
	int y;
	int height;
	int label_w;
	int label_prefix_len;
	int label_prefix_w;
	int label_suffix_w;
	int label_indent;
	double label_avail_w;
	double bar_x;
	double bar_w;
	double percent_x;
	double percent_w;
	struct vlmx_rect media_buttons[VL_MEDIA_BUTTON_COUNT];
};

static inline struct vlmx_key vlmx_row_key(const struct vlmx_row *row) {
	return (struct vlmx_key){.kind = row->kind, .index = row->index,
		.valid = true};
}

struct vlmx_group_id {
	char identity[VL_MAX_NAME * 2];
	uint32_t id;
};

struct vlmx_held_stream {
	char key[VL_MAX_NAME * 3];
	char label[VL_MAX_LABEL];
	struct vlmx_media_target media_target;
	uint32_t index;
	int volume;
	bool mute;
	bool matched;
	uint64_t expires_ms;
	bool valid;
};

struct vlmx_override {
	struct vlmx_key key;
	bool has_volume;
	int volume;
	bool has_mute;
	bool mute;
	uint64_t expires_ms;
};

struct vlmx_layout {
	int inner_x;
	int inner_y;
	int inner_w;
	int inner_h;
	int line_h;
	int content_h;
	int scroll_max;
	double cell_w;
	double label_col_w;
	double bar_w;
	double percent_col_w;
};

struct vlmx_state {
	bool running;
	bool visible;

	struct vlmx_config config;
	char *config_path;
	const struct vlmx_config_override *cli_overrides;
	size_t cli_override_count;
	struct vlmx_config_override *dynamic_overrides;
	size_t dynamic_override_count;
	size_t dynamic_override_capacity;

	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wp_viewporter *viewporter;
	struct wp_cursor_shape_manager_v1 *cursor_shape_manager;
	struct wl_list outputs;
	struct wl_list seats;

	struct vlmx_surface *panel;
	struct vlmx_surface *backdrop;

	cairo_surface_t *scratch_surface;
	cairo_t *scratch_cairo;
	PangoContext *scratch_pango;

	struct vlmx_audio *audio;
	struct vlmx_media *media;
	int ipc_fd;
	int signal_fd;
	char *socket_path;

	struct vlmx_row *rows;
	size_t row_count;

	struct vlmx_group_id *group_ids;
	size_t group_id_count;
	size_t group_id_capacity;
	uint32_t next_group_id;

	struct vlmx_held_stream held_streams[VLMX_MAX_OVERRIDES];

	// Last real stream list, used to detect streams that vanished so they
	// can be held briefly across a pause/resume.
	struct vlmx_audio_stream *last_streams;
	size_t last_stream_count;
	size_t last_stream_capacity;

	struct vlmx_override overrides[VLMX_MAX_OVERRIDES];

	bool selection_touched;

	struct vlmx_key media_hovered;
	int media_hovered_button;
	struct vlmx_key media_pressed;
	int media_pressed_button;

	struct vlmx_key hovered;
	struct vlmx_key selected;
	struct vlmx_key drag_key;
	struct vlmx_key press_mute_key;
	bool dragging;

	uint32_t pressed_key;
	bool pressed_key_valid;
	bool repeat_active;
	uint64_t repeat_next_ms;
	int repeat_delay_ms;
	int repeat_rate_ms;
	bool repeat_shift;

	double scroll_accum;
	double volume_accum;
	int scroll_offset;
	bool label_scroll_active;
	struct vlmx_key label_scroll_key;
	int label_scroll_width;
	int label_scroll_max;
	int label_scroll_offset;
	int label_scroll_dir;
	int label_scroll_hold;
	uint64_t label_scroll_next_ms;
	uint64_t timeout_deadline_ms;

	struct vlmx_layout layout;
};

// state.c
void state_init(struct vlmx_state *state);
void state_finish(struct vlmx_state *state);
bool state_sync_rows(struct vlmx_state *state);
void state_panel_content_changed(struct vlmx_state *state);
void state_show(struct vlmx_state *state);
void state_hide(struct vlmx_state *state);
void state_request_exit(struct vlmx_state *state);
bool state_reload_config(struct vlmx_state *state);
bool state_apply_config_overrides(struct vlmx_state *state,
	const struct vlmx_config_override *overrides, size_t count);
void state_handle_key(struct vlmx_state *state, uint32_t key, bool pressed,
	bool shift);
void state_set_repeat_info(struct vlmx_state *state, int rate, int delay);
void state_timeout_reset(struct vlmx_state *state);
void state_repeat_stop(struct vlmx_state *state);
void state_set_row_volume(struct vlmx_state *state, size_t row_idx, int volume);
void state_adjust_row_volume(struct vlmx_state *state, size_t row_idx, int delta);
void state_toggle_row_mute(struct vlmx_state *state, size_t row_idx);
void state_select_step(struct vlmx_state *state, int dir);
void state_adjust_selected(struct vlmx_state *state, int dir, bool fine);
void state_toggle_selected_mute(struct vlmx_state *state);
void state_media_command(struct vlmx_state *state, struct vlmx_key row_key,
	enum vlmx_media_button button);
void state_scroll(struct vlmx_state *state, double amount);
int state_next_timeout_ms(struct vlmx_state *state);
void state_tick(struct vlmx_state *state);
void state_mark_panel_dirty(struct vlmx_state *state);
bool state_media_controls_visible(const struct vlmx_state *state);

// wayland.c
bool wayland_init(struct vlmx_state *state);
void wayland_finish(struct vlmx_state *state);
void surface_create_panel(struct vlmx_state *state);
void surface_create_backdrop(struct vlmx_state *state);
void surface_destroy(struct vlmx_surface *surface);
void surface_mark_dirty(struct vlmx_surface *surface);
void surface_send_frame(struct vlmx_surface *surface);
int surface_scale(struct vlmx_surface *surface);
struct vlmx_output *wayland_configured_output(struct vlmx_state *state);

// render.c
void measure_panel(struct vlmx_state *state, int *width, int *height);
void panel_required_size(struct vlmx_state *state, int *width, int *height);
void layout_rows(struct vlmx_state *state, PangoContext *pango,
	int width, int height);
void ensure_panel_layout(struct vlmx_state *state);
void configure_text(cairo_t *cairo, PangoContext *pango);
void render_panel(struct vlmx_surface *surface);
void render_backdrop(struct vlmx_surface *surface);
bool row_at(struct vlmx_state *state, double x, double y, size_t *out_idx);
bool media_button_at(struct vlmx_state *state, double x, double y,
	struct vlmx_key *out_key, int *out_button);

// audio.c
struct vlmx_audio *audio_create(void);
void audio_destroy(struct vlmx_audio *audio);
int audio_get_fd(struct vlmx_audio *audio);
void audio_handle_wakeup(struct vlmx_audio *audio);
void audio_tick(struct vlmx_audio *audio);
int audio_next_timeout_ms(struct vlmx_audio *audio);
bool audio_snapshot(struct vlmx_audio *audio,
	struct vlmx_audio_snapshot *snapshot);
void audio_snapshot_free(struct vlmx_audio_snapshot *snapshot);
void audio_set_volume(struct vlmx_audio *audio, enum vlmx_row_kind kind,
	uint32_t index, int percent);
void audio_set_mute(struct vlmx_audio *audio, enum vlmx_row_kind kind,
	uint32_t index, bool mute);

// media.c
struct vlmx_media *media_create(void);
void media_destroy(struct vlmx_media *media);
int media_get_fd(struct vlmx_media *media);
void media_handle_wakeup(struct vlmx_media *media);
void media_target_status(struct vlmx_media *media,
	const struct vlmx_media_target *target, bool *has_player, bool *playing);
void media_target_command(struct vlmx_media *media,
	const struct vlmx_media_target *target, enum vlmx_media_command command);

// ipc.c
bool ipc_init(struct vlmx_state *state);
void ipc_finish(struct vlmx_state *state);
void ipc_handle_readable(struct vlmx_state *state);
int ipc_client_command(const char *command, char *reply, size_t reply_size);
int ipc_client_command_overrides(const char *command,
	const char *config_path,
	const struct vlmx_config_override *overrides, size_t count,
	char *reply, size_t reply_size);
const char *ipc_socket_path(void);

// main.c
uint64_t vlmx_now_ms(void);
bool vlmx_command_format(const struct vlmx_command *command, char *out,
	size_t out_size);
bool vlmx_command_parse_line(const char *line, struct vlmx_command *out);

// state.c
bool vlmx_command_apply(struct vlmx_state *state,
	const struct vlmx_command *command);

#endif
