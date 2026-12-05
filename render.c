#include <math.h>
#include <stdio.h>
#include <string.h>

#include "vlmx.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void set_source_color(cairo_t *cairo, uint32_t color) {
	double r = ((color >> 24) & 0xFF) / 255.0;
	double g = ((color >> 16) & 0xFF) / 255.0;
	double b = ((color >> 8) & 0xFF) / 255.0;
	double a = (color & 0xFF) / 255.0;
	cairo_set_source_rgba(cairo, r, g, b, a);
}

static guint16 color_channel16(uint32_t color, int shift) {
	guint16 value = (color >> shift) & 0xFF;
	return (guint16)((value << 8) | value);
}

static guint16 color_alpha16(uint32_t color) {
	guint16 value = color & 0xFF;
	return (guint16)((value << 8) | value);
}

static double min_double(double a, double b) {
	return a < b ? a : b;
}

static void rounded_rect(cairo_t *cairo, double x, double y, double w,
		double h, struct vlmx_directional radii) {
	if (w <= 0 || h <= 0) {
		return;
	}
	double max_r = min_double(w / 2.0, h / 2.0);
	double tl = radii.top < max_r ? radii.top : max_r;
	double tr = radii.right < max_r ? radii.right : max_r;
	double br = radii.bottom < max_r ? radii.bottom : max_r;
	double bl = radii.left < max_r ? radii.left : max_r;
	if (tl < 0) tl = 0;
	if (tr < 0) tr = 0;
	if (br < 0) br = 0;
	if (bl < 0) bl = 0;

	cairo_new_sub_path(cairo);
	cairo_arc(cairo, x + w - tr, y + tr, tr, -M_PI / 2.0, 0);
	cairo_arc(cairo, x + w - br, y + h - br, br, 0, M_PI / 2.0);
	cairo_arc(cairo, x + bl, y + h - bl, bl, M_PI / 2.0, M_PI);
	cairo_arc(cairo, x + tl, y + tl, tl, M_PI, 3.0 * M_PI / 2.0);
	cairo_close_path(cairo);
}

static int measure_text_width(PangoContext *pango,
		PangoFontDescription *desc, const char *text) {
	PangoLayout *layout = pango_layout_new(pango);
	pango_layout_set_font_description(layout, desc);
	pango_layout_set_text(layout, text, -1);
	int w = 0, h = 0;
	pango_layout_get_pixel_size(layout, &w, &h);
	g_object_unref(layout);
	return w;
}

static int measure_digits(int value) {
	int digits = 1;
	while (value >= 10) {
		value /= 10;
		digits++;
	}
	return digits;
}

static int count_sections(const struct vlmx_state *state) {
	int sections = 0;
	int prev_group = -1;
	for (size_t i = 0; i < state->row_count; i++) {
		int group;
		switch (state->rows[i].kind) {
		case VL_ROW_SINK:
			group = 0;
			break;
		case VL_ROW_STREAM:
			group = 1;
			break;
		case VL_ROW_SOURCE:
			group = 2;
			break;
		default:
			group = 3;
			break;
		}
		if (group != prev_group) {
			sections++;
			prev_group = group;
		}
	}
	return sections;
}

static int content_height(const struct vlmx_state *state, int line_h) {
	if (state->row_count == 0) {
		return 0;
	}
	int sections = count_sections(state);
	int gaps = (int)state->row_count - sections;
	return (int)state->row_count * line_h +
		gaps * state->config.row_spacing +
		(sections > 1 ? (sections - 1) * state->config.section_spacing : 0);
}

static void base_metrics(struct vlmx_state *state, PangoContext *pango,
		struct vlmx_layout *out) {
	struct vlmx_config *config = &state->config;

	char zeros[33];
	memset(zeros, '0', 32);
	zeros[32] = '\0';
	int zeros_w = measure_text_width(pango, config->font_desc, zeros);
	double cell_w = zeros_w > 0 ? (double)zeros_w / 32.0 : 8.0;
	if (cell_w < 1.0) {
		cell_w = 1.0;
	}
	PangoLayout *layout = pango_layout_new(pango);
	pango_layout_set_font_description(layout, config->font_desc);
	pango_layout_set_text(layout, "Ag", -1);
	int w = 0, h = 0;
	pango_layout_get_pixel_size(layout, &w, &h);
	g_object_unref(layout);
	int line_h = h > 0 ? h : 1;

	int percent_cols = measure_digits(config->max_volume) +
		(int)strlen(config->percent_suffix);
	if (percent_cols < 4) {
		percent_cols = 4;
	}
	double percent_col_w = cell_w * percent_cols;
	int mute_w = measure_text_width(pango, config->font_desc,
		config->mute_text);
	if (mute_w > percent_col_w) {
		percent_col_w = mute_w;
	}

	out->cell_w = cell_w;
	out->line_h = line_h;
	out->label_col_w = cell_w * config->label_width;
	out->bar_w = cell_w * config->bar_size;
	out->percent_col_w = percent_col_w;
	out->content_h = content_height(state, line_h);
	int border = config->border_size * 2;
	out->natural_width = border + config->padding.left +
		config->padding.right + (int)ceil(out->label_col_w +
		out->bar_w + out->percent_col_w);
	out->natural_height = border + config->padding.top +
		config->padding.bottom + out->content_h;
}

void measure_panel(struct vlmx_state *state, int *width, int *height) {
	struct vlmx_layout metrics;
	memset(&metrics, 0, sizeof(metrics));
	base_metrics(state, state->scratch_pango, &metrics);
	*width = metrics.natural_width;
	*height = metrics.natural_height;
}

void layout_rows(struct vlmx_state *state, PangoContext *pango, int width,
		int height) {
	struct vlmx_layout layout;
	memset(&layout, 0, sizeof(layout));
	base_metrics(state, pango, &layout);

	struct vlmx_config *config = &state->config;
	int border = config->border_size;
	layout.inner_x = border + config->padding.left;
	layout.inner_y = border + config->padding.top;
	layout.inner_w = width - border * 2 - config->padding.left -
		config->padding.right;
	layout.inner_h = height - border * 2 - config->padding.top -
		config->padding.bottom;
	if (layout.inner_w < 0) {
		layout.inner_w = 0;
	}
	if (layout.inner_h < 0) {
		layout.inner_h = 0;
	}
	layout.scroll_max = layout.content_h > layout.inner_h ?
		layout.content_h - layout.inner_h : 0;
	if (state->scroll_offset > layout.scroll_max) {
		state->scroll_offset = layout.scroll_max;
	}
	if (state->scroll_offset < 0) {
		state->scroll_offset = 0;
	}

	double bar_x = layout.inner_x + layout.label_col_w;
	double percent_x = layout.inner_x + layout.inner_w -
		layout.percent_col_w;
	int y = 0;
	int prev_group = -1;
	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_row *row = &state->rows[i];
		int group;
		switch (row->kind) {
		case VL_ROW_SINK:
			group = 0;
			break;
		case VL_ROW_STREAM:
			group = 1;
			break;
		case VL_ROW_SOURCE:
			group = 2;
			break;
		default:
			group = 3;
			break;
		}
		if (prev_group >= 0) {
			y += group != prev_group ?
				config->section_spacing : config->row_spacing;
		}
		prev_group = group;
		row->y = y;
		row->height = layout.line_h;
		row->bar_x = bar_x;
		row->bar_w = layout.bar_w;
		row->percent_x = percent_x;
		row->percent_w = layout.percent_col_w;
		y += layout.line_h;
	}
	state->layout = layout;
}

static void draw_label(cairo_t *cairo, PangoContext *pango,
		struct vlmx_config *config, const char *text, double x, double y,
		double width, uint32_t color) {
	PangoLayout *layout = pango_layout_new(pango);
	pango_layout_set_font_description(layout, config->font_desc);
	pango_layout_set_text(layout, text, -1);
	pango_layout_set_width(layout, (int)(width * PANGO_SCALE));
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	set_source_color(cairo, color);
	cairo_move_to(cairo, x, y);
	pango_cairo_show_layout(cairo, layout);
	g_object_unref(layout);
}

static void draw_percent(cairo_t *cairo, PangoContext *pango,
		struct vlmx_config *config, const char *text, double column_x,
		double column_w, double y, uint32_t color) {
	PangoLayout *layout = pango_layout_new(pango);
	pango_layout_set_font_description(layout, config->font_desc);
	pango_layout_set_text(layout, text, -1);
	int text_w = 0, text_h = 0;
	pango_layout_get_pixel_size(layout, &text_w, &text_h);
	set_source_color(cairo, color);
	cairo_move_to(cairo, column_x + column_w - text_w, y);
	pango_cairo_show_layout(cairo, layout);
	g_object_unref(layout);
}

static void draw_bar(cairo_t *cairo, PangoContext *pango,
		struct vlmx_config *config, const struct vlmx_row *row, double x,
		double y, double bar_w) {
	int fill = 0;
	int volume = row->volume;
	if (volume < 0) volume = 0;
	if (volume > 100) volume = 100;
	fill = (int)lround((double)volume * config->bar_size / 100.0);
	if (fill < 0) fill = 0;
	if (fill > config->bar_size) fill = config->bar_size;

	uint32_t fill_color = row->mute ? config->muted_color :
		config->bar_fill_color;
	uint32_t empty_color = config->bar_empty_color;

	size_t fill_len = strlen(config->bar_fill_char);
	size_t empty_len = strlen(config->bar_empty_char);
	size_t total_len = fill_len * (size_t)fill +
		empty_len * (size_t)(config->bar_size - fill);
	char *text = malloc(total_len + 1);
	if (text == NULL) {
		return;
	}
	char *p = text;
	for (int i = 0; i < fill; i++) {
		memcpy(p, config->bar_fill_char, fill_len);
		p += fill_len;
	}
	for (int i = fill; i < config->bar_size; i++) {
		memcpy(p, config->bar_empty_char, empty_len);
		p += empty_len;
	}
	*p = '\0';
	size_t fill_bytes = fill_len * (size_t)fill;

	PangoLayout *layout = pango_layout_new(pango);
	pango_layout_set_font_description(layout, config->font_desc);
	pango_layout_set_text(layout, text, (int)total_len);
	PangoAttrList *attrs = pango_attr_list_new();
	if (fill_bytes > 0) {
		PangoAttribute *fg = pango_attr_foreground_new(
			color_channel16(fill_color, 24),
			color_channel16(fill_color, 16),
			color_channel16(fill_color, 8));
		PangoAttribute *alpha = pango_attr_foreground_alpha_new(
			color_alpha16(fill_color));
		fg->start_index = 0;
		fg->end_index = (guint)fill_bytes;
		alpha->start_index = 0;
		alpha->end_index = (guint)fill_bytes;
		pango_attr_list_insert(attrs, fg);
		pango_attr_list_insert(attrs, alpha);
	}
	if (total_len > fill_bytes) {
		PangoAttribute *fg = pango_attr_foreground_new(
			color_channel16(empty_color, 24),
			color_channel16(empty_color, 16),
			color_channel16(empty_color, 8));
		PangoAttribute *alpha = pango_attr_foreground_alpha_new(
			color_alpha16(empty_color));
		fg->start_index = (guint)fill_bytes;
		fg->end_index = (guint)total_len;
		alpha->start_index = (guint)fill_bytes;
		alpha->end_index = (guint)total_len;
		pango_attr_list_insert(attrs, fg);
		pango_attr_list_insert(attrs, alpha);
	}
	pango_layout_set_attributes(layout, attrs);
	pango_attr_list_unref(attrs);

	int layout_w = 0, layout_h = 0;
	pango_layout_get_pixel_size(layout, &layout_w, &layout_h);
	if (bar_w > 0 && layout_w > bar_w) {
		cairo_save(cairo);
		cairo_rectangle(cairo, x, y - 2, bar_w, layout_h + 4);
		cairo_clip(cairo);
		cairo_move_to(cairo, x, y);
		pango_cairo_show_layout(cairo, layout);
		cairo_restore(cairo);
	} else {
		cairo_move_to(cairo, x, y);
		pango_cairo_show_layout(cairo, layout);
	}
	g_object_unref(layout);
	free(text);
}

static bool row_selected(const struct vlmx_state *state,
		const struct vlmx_row *row) {
	if (row->kind == VL_ROW_MESSAGE) {
		return false;
	}
	struct vlmx_key key = {.kind = row->kind, .index = row->index,
		.valid = true};
	return vlmx_key_eq(key, state->selected);
}

static bool row_hovered(const struct vlmx_state *state,
		const struct vlmx_row *row) {
	if (row->kind == VL_ROW_MESSAGE) {
		return false;
	}
	struct vlmx_key key = {.kind = row->kind, .index = row->index,
		.valid = true};
	if (vlmx_key_eq(key, state->hovered)) {
		return true;
	}
	return state->dragging && vlmx_key_eq(key, state->drag_key);
}

static double surface_scale(struct vlmx_surface *surface) {
	if (surface->surface_output != NULL &&
			surface->surface_output->scale > 0) {
		return surface->surface_output->scale;
	}
	if (surface->layer_output != NULL &&
			surface->layer_output->scale > 0) {
		return surface->layer_output->scale;
	}
	return 1.0;
}

void render_panel(struct vlmx_surface *surface) {
	struct vlmx_state *state = surface->state;
	struct vlmx_config *config = &state->config;
	struct vlmx_pool_buffer *buffer = surface->current_buffer;
	cairo_t *cairo = buffer->cairo;
	PangoContext *pango = buffer->pango;
	double scale = surface_scale(surface);

	cairo_save(cairo);
	cairo_scale(cairo, scale, scale);
	cairo_set_operator(cairo, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cairo, 0, 0, 0, 0);
	cairo_paint(cairo);
	cairo_set_operator(cairo, CAIRO_OPERATOR_OVER);

	int width = surface->width;
	int height = surface->height;
	int border = config->border_size;

	if (border > 0) {
		rounded_rect(cairo, 0, 0, width, height,
			config->border_radius);
		set_source_color(cairo, config->border_color);
		cairo_fill(cairo);
		struct vlmx_directional inner_radius = {
			.top = config->border_radius.top > border ?
				config->border_radius.top - border : 0,
			.right = config->border_radius.right > border ?
				config->border_radius.right - border : 0,
			.bottom = config->border_radius.bottom > border ?
				config->border_radius.bottom - border : 0,
			.left = config->border_radius.left > border ?
				config->border_radius.left - border : 0,
		};
		rounded_rect(cairo, border, border, width - 2 * border,
			height - 2 * border, inner_radius);
		set_source_color(cairo, config->background_color);
		cairo_fill(cairo);
	} else {
		rounded_rect(cairo, 0, 0, width, height,
			config->border_radius);
		set_source_color(cairo, config->background_color);
		cairo_fill(cairo);
	}

	layout_rows(state, pango, width, height);
	struct vlmx_layout *layout = &state->layout;

	cairo_save(cairo);
	cairo_rectangle(cairo, layout->inner_x, layout->inner_y,
		layout->inner_w, layout->inner_h);
	cairo_clip(cairo);

	// Draw highlights first so text sits on top of them.
	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_row *row = &state->rows[i];
		if (row->kind == VL_ROW_MESSAGE) {
			continue;
		}
		double y = layout->inner_y + row->y - state->scroll_offset;
		double row_h = layout->line_h + config->row_spacing;
		if (y + row_h < layout->inner_y ||
				y > layout->inner_y + layout->inner_h) {
			continue;
		}
		if (row_selected(state, row)) {
			rounded_rect(cairo, layout->inner_x, y,
				layout->inner_w, row_h,
				(struct vlmx_directional){4, 4, 4, 4});
			set_source_color(cairo, config->selected_color);
			cairo_fill(cairo);
		}
		if (row_hovered(state, row)) {
			rounded_rect(cairo, layout->inner_x, y,
				layout->inner_w, row_h,
				(struct vlmx_directional){4, 4, 4, 4});
			set_source_color(cairo, config->hover_color);
			cairo_fill(cairo);
		}
	}

	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_row *row = &state->rows[i];
		double y = layout->inner_y + row->y - state->scroll_offset;
		if (y + row->height < layout->inner_y ||
				y > layout->inner_y + layout->inner_h) {
			continue;
		}
		bool message = row->kind == VL_ROW_MESSAGE;
		uint32_t text_color = (row->mute || message) ?
			config->muted_color : config->text_color;
		draw_label(cairo, pango, config, row->label, layout->inner_x, y,
			layout->label_col_w, text_color);
		if (message) {
			continue;
		}
		draw_bar(cairo, pango, config, row, row->bar_x, y, row->bar_w);

		char percent[64];
		if (row->mute) {
			snprintf(percent, sizeof(percent), "%s",
				config->mute_text);
		} else {
			snprintf(percent, sizeof(percent), "%d%s", row->volume,
				config->percent_suffix);
		}
		draw_percent(cairo, pango, config, percent, row->percent_x,
			row->percent_w, y, text_color);
	}

	cairo_restore(cairo);
	cairo_restore(cairo);
}

void render_backdrop(struct vlmx_surface *surface) {
	struct vlmx_state *state = surface->state;
	struct vlmx_pool_buffer *buffer = surface->current_buffer;
	cairo_t *cairo = buffer->cairo;
	double scale = surface_scale(surface);
	cairo_save(cairo);
	cairo_scale(cairo, scale, scale);
	cairo_set_operator(cairo, CAIRO_OPERATOR_SOURCE);
	set_source_color(cairo, state->config.backdrop_color);
	cairo_paint(cairo);
	cairo_restore(cairo);
}

bool row_at(struct vlmx_state *state, double x, double y, size_t *out_idx) {
	struct vlmx_layout *layout = &state->layout;
	if (x < layout->inner_x || x >= layout->inner_x + layout->inner_w ||
			y < layout->inner_y ||
			y >= layout->inner_y + layout->inner_h) {
		return false;
	}
	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_row *row = &state->rows[i];
		double row_y = layout->inner_y + row->y - state->scroll_offset;
		double row_h = layout->line_h + state->config.row_spacing;
		if (y >= row_y && y < row_y + row_h) {
			if (out_idx != NULL) {
				*out_idx = i;
			}
			return true;
		}
	}
	return false;
}
