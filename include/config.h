#ifndef VLMX_CONFIG_H
#define VLMX_CONFIG_H

#include <pango/pango.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "types.h"

#include "wlr-layer-shell-unstable-v1-client-protocol.h"

struct vlmx_config {
	char *font;
	PangoFontDescription *font_desc;

	int width;
	int max_height;
	struct vlmx_directional padding;
	struct vlmx_directional margin;
	int border_size;
	struct vlmx_directional border_radius;

	uint32_t background_color;
	uint32_t border_color;
	uint32_t text_color;
	uint32_t row_background_color;
	uint32_t row_text_color;
	uint32_t row_border_color;
	bool row_text_color_set;
	uint32_t bar_fill_color;
	uint32_t bar_empty_color;
	uint32_t bar_border_color;
	uint32_t muted_color;
	uint32_t hover_color;
	uint32_t selected_color;

	bool show_bar;
	bool show_media_controls;
	int bar_width;
	int bar_height;
	int bar_radius;
	int bar_border_size;
	struct vlmx_directional row_padding;
	int row_border_size;
	int label_width;
	int long_label_width;
	bool auto_label_width;
	int column_spacing;
	int row_spacing;
	int section_spacing;
	char *percent_suffix;
	char *mute_text;

	char *sink_label;
	char *source_label;

	int volume_step;
	int scroll_step;
	int max_volume_sink;
	int max_volume_streams;
	int max_volume_source;

	bool close_on_click_outside;
	bool show_sink;
	bool show_streams;
	bool group_streams;
	bool show_source;
	bool show_source_streams;
	bool wheel_adjusts_volume;
	bool keybinds;
	int stream_hold_ms;
	int timeout_ms;

	char *output;
	uint32_t layer;
	uint32_t anchor;
};

struct vlmx_config_override {
	char *name;
	char *value;
};

void config_init_defaults(struct vlmx_config *config);
void config_finish(struct vlmx_config *config);
bool config_apply_option(struct vlmx_config *config, const char *name,
	const char *value);
bool config_apply_overrides(struct vlmx_config *config,
	const struct vlmx_config_override *overrides, size_t count);
bool config_load_file(struct vlmx_config *config, const char *path);
bool config_load_file_required(struct vlmx_config *config, const char *path);
char *config_expand_path(const char *path);
char *config_default_path(void);
int config_max_volume_for_kind(const struct vlmx_config *config,
	enum vlmx_row_kind kind);
int config_bar_border_size(const struct vlmx_config *config);

#endif
