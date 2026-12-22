#include <math.h>
#include <stdio.h>
#include <string.h>

#include "vlmx.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define ROW_RADIUS 4.0

static void set_source_color(cairo_t *cairo, uint32_t color) {
	double r = ((color >> 24) & 0xFF) / 255.0;
	double g = ((color >> 16) & 0xFF) / 255.0;
	double b = ((color >> 8) & 0xFF) / 255.0;
	double a = (color & 0xFF) / 255.0;
	cairo_set_source_rgba(cairo, r, g, b, a);
}

void configure_text(cairo_t *cairo, PangoContext *pango) {
	cairo_font_options_t *opts = cairo_font_options_create();
	cairo_font_options_set_antialias(opts, CAIRO_ANTIALIAS_GRAY);
	cairo_font_options_set_hint_style(opts, CAIRO_HINT_STYLE_FULL);
	cairo_font_options_set_hint_metrics(opts, CAIRO_HINT_METRICS_ON);
	cairo_set_font_options(cairo, opts);
	pango_cairo_context_set_font_options(pango, opts);
	cairo_font_options_destroy(opts);
}

static double min_double(double a, double b) {
	return a < b ? a : b;
}

static void rounded_rect_radii(cairo_t *cairo, double x, double y, double w,
		double h, double tl, double tr, double br, double bl) {
	if (w <= 0 || h <= 0) {
		return;
	}
	double max_r = min_double(w / 2.0, h / 2.0);
	if (tl > max_r) tl = max_r;
	if (tr > max_r) tr = max_r;
	if (br > max_r) br = max_r;
	if (bl > max_r) bl = max_r;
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

static void rounded_rect(cairo_t *cairo, double x, double y, double w,
		double h, struct vlmx_directional radii) {
	rounded_rect_radii(cairo, x, y, w, h, radii.top, radii.right,
		radii.bottom, radii.left);
}

static void rounded_rect_uniform(cairo_t *cairo, double x, double y,
		double w, double h, double radius) {
	rounded_rect_radii(cairo, x, y, w, h, radius, radius, radius, radius);
}

static void fill_rounded_uniform(cairo_t *cairo, double x, double y,
		double w, double h, double radius, uint32_t color) {
	rounded_rect_uniform(cairo, x, y, w, h, radius);
	set_source_color(cairo, color);
	cairo_fill(cairo);
}

static void fill_rounded_border(cairo_t *cairo, double x, double y,
		double w, double h, double radius, int border_size,
		uint32_t color) {
	if (border_size <= 0 || (color & 0xFF) == 0 || w <= 0 || h <= 0) {
		return;
	}
	double max_radius = min_double(w, h) / 2.0;
	if (radius > max_radius) radius = max_radius;
	if (radius < 0) radius = 0;
	double n = border_size;
	double limit = min_double(w, h) / 2.0;
	if (n > limit) {
		n = limit;
	}
	if (n <= 0) {
		return;
	}
	cairo_new_path(cairo);
	rounded_rect_uniform(cairo, x, y, w, h, radius);
	double inner_w = w - 2.0 * n;
	double inner_h = h - 2.0 * n;
	if (inner_w > 0 && inner_h > 0) {
		double inner_radius = radius - n;
		if (inner_radius < 0) {
			inner_radius = 0;
		}
		double max_inner = min_double(inner_w, inner_h) / 2.0;
		if (inner_radius > max_inner) {
			inner_radius = max_inner;
		}
		rounded_rect_uniform(cairo, x + n, y + n, inner_w, inner_h,
			inner_radius);
		cairo_set_fill_rule(cairo, CAIRO_FILL_RULE_EVEN_ODD);
	} else {
		cairo_set_fill_rule(cairo, CAIRO_FILL_RULE_WINDING);
	}
	set_source_color(cairo, color);
	cairo_fill(cairo);
	cairo_set_fill_rule(cairo, CAIRO_FILL_RULE_WINDING);
}

static int measure_text_width_n(PangoContext *pango,
		PangoFontDescription *desc, const char *text, int len) {
	PangoLayout *layout = pango_layout_new(pango);
	pango_layout_set_font_description(layout, desc);
	pango_layout_set_text(layout, text, len);
	int w = 0, h = 0;
	pango_layout_get_pixel_size(layout, &w, &h);
	g_object_unref(layout);
	return w;
}

static int measure_text_width(PangoContext *pango,
		PangoFontDescription *desc, const char *text) {
	return measure_text_width_n(pango, desc, text, -1);
}

static int row_group(enum vlmx_row_kind kind) {
	switch (kind) {
	case VL_ROW_SINK:
	case VL_ROW_STREAM:
	case VL_ROW_STREAM_GROUP:
		return 0;
	case VL_ROW_SOURCE:
	case VL_ROW_SOURCE_STREAM:
		return 1;
	default:
		return 2;
	}
}

static int count_sections(const struct vlmx_state *state) {
	int sections = 0;
	int prev_group = -1;
	for (size_t i = 0; i < state->row_count; i++) {
		int group = row_group(state->rows[i].kind);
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
	int row_h = line_h + state->config.row_padding.top +
		state->config.row_padding.bottom;
	return (int)state->row_count * row_h +
		gaps * state->config.row_spacing +
		(sections > 1 ? (sections - 1) * state->config.section_spacing : 0);
}

static bool row_selected(const struct vlmx_state *state,
		const struct vlmx_row *row) {
	if (row->kind == VL_ROW_MESSAGE) {
		return false;
	}
	struct vlmx_key key = vlmx_row_key(row);
	return vlmx_key_eq(key, state->selected);
}

static bool row_hovered(const struct vlmx_state *state,
		const struct vlmx_row *row) {
	if (row->kind == VL_ROW_MESSAGE) {
		return false;
	}
	struct vlmx_key key = vlmx_row_key(row);
	if (vlmx_key_eq(key, state->hovered)) {
		return true;
	}
	return state->dragging && vlmx_key_eq(key, state->drag_key);
}

static bool row_media_visible(const struct vlmx_state *state,
		const struct vlmx_row *row) {
	if (!state->config.show_media_controls || !row->media_controls) {
		return false;
	}
	struct vlmx_key key = vlmx_row_key(row);
	return vlmx_key_eq(key, state->hovered) ||
		vlmx_key_eq(key, state->selected);
}

static int row_indent_levels(const struct vlmx_row *row) {
	int levels = 0;
	if (row->container_id != 0 && row->kind != VL_ROW_SINK &&
			row->kind != VL_ROW_SOURCE) {
		levels++;
	}
	if (row->kind == VL_ROW_STREAM && row->group_id != 0) {
		levels++;
	}
	return levels;
}

static double auto_label_col_w(struct vlmx_state *state, PangoContext *pango,
		double cell_w, double fallback) {
	double widest = 0;
	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_row *row = &state->rows[i];
		double label_w = measure_text_width(pango, state->config.font_desc,
			row->label);
		label_w += cell_w * 2.0 * row_indent_levels(row);
		if (label_w > widest) {
			widest = label_w;
		}
	}
	return widest > 0 ? ceil(widest) : fallback;
}

static bool state_uses_long_label_width(struct vlmx_state *state,
		PangoContext *pango, double normal_col_w) {
	struct vlmx_config *config = &state->config;
	if (config->long_label_width <= config->label_width) {
		return false;
	}
	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_row *row = &state->rows[i];
		if (row->kind == VL_ROW_MESSAGE) {
			continue;
		}
		int label_w = measure_text_width(pango, config->font_desc,
			row->label);
		if ((double)label_w > normal_col_w) {
			return true;
		}
	}
	return false;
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
	int border_n = config_bar_border_size(config);
	int bar_outer_h = config->show_bar ?
		config->bar_height + 2 * border_n : 0;
	int line_h = h > 0 ? h : 1;
	if (bar_outer_h > line_h) {
		line_h = bar_outer_h;
	}

	int max_volume = 100;
	if (config->max_volume_sink > max_volume) {
		max_volume = config->max_volume_sink;
	}
	if (config->max_volume_streams > max_volume) {
		max_volume = config->max_volume_streams;
	}
	if (config->max_volume_source > max_volume) {
		max_volume = config->max_volume_source;
	}
	char max_percent[64];
	snprintf(max_percent, sizeof(max_percent), "%d%s", max_volume,
		config->percent_suffix);
	int percent_col_w = measure_text_width(pango, config->font_desc,
		max_percent);
	int mute_w = measure_text_width(pango, config->font_desc,
		config->mute_text);
	if (mute_w > percent_col_w) {
		percent_col_w = mute_w;
	}

	out->cell_w = cell_w;
	out->line_h = line_h;
	double normal_label_col_w = ceil(cell_w * config->label_width);
	if (config->auto_label_width) {
		out->label_col_w = auto_label_col_w(state, pango, cell_w,
			normal_label_col_w);
	} else {
		int label_width = config->label_width;
		if (state_uses_long_label_width(state, pango,
				normal_label_col_w)) {
			label_width = config->long_label_width;
		}
		out->label_col_w = ceil(cell_w * label_width);
	}
	out->bar_w = config->show_bar ?
		config->bar_width + 2 * border_n : 0;
	out->percent_col_w = percent_col_w;
	out->content_h = content_height(state, line_h);
}

void measure_panel(struct vlmx_state *state, int *width, int *height) {
	struct vlmx_layout metrics;
	memset(&metrics, 0, sizeof(metrics));
	base_metrics(state, state->scratch_pango, &metrics);
	struct vlmx_config *config = &state->config;
	int border = config->border_size * 2;
	int gaps = config->show_bar ?
		config->column_spacing * 2 : config->column_spacing;
	*width = border + config->padding.left + config->padding.right +
		config->row_padding.left + config->row_padding.right +
		(int)ceil(metrics.label_col_w + metrics.bar_w +
			metrics.percent_col_w) + gaps;
	*height = border + config->padding.top + config->padding.bottom +
		metrics.content_h;
}

void panel_required_size(struct vlmx_state *state, int *width, int *height) {
	int natural_w = 0;
	int natural_h = 0;
	measure_panel(state, &natural_w, &natural_h);
	int req_w = state->config.width > natural_w ?
		state->config.width : natural_w;
	int req_h = natural_h;
	if (state->config.max_height > 0 &&
			req_h > state->config.max_height) {
		req_h = state->config.max_height;
	}
	*width = req_w < 1 ? 1 : req_w;
	*height = req_h < 1 ? 1 : req_h;
}

void ensure_panel_layout(struct vlmx_state *state) {
	struct vlmx_surface *panel = state->panel;
	if (panel == NULL || !panel->configured) {
		return;
	}
	layout_rows(state, state->scratch_pango, panel->width, panel->height);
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
	int row_h = layout.line_h + config->row_padding.top +
		config->row_padding.bottom;
	layout.scroll_max = layout.content_h > layout.inner_h ?
		layout.content_h - layout.inner_h : 0;
	if (state->scroll_offset > layout.scroll_max) {
		state->scroll_offset = layout.scroll_max;
	}
	if (state->scroll_offset < 0) {
		state->scroll_offset = 0;
	}

	int content_x = layout.inner_x + config->row_padding.left;
	int content_w = layout.inner_w - config->row_padding.left -
		config->row_padding.right;
	if (content_w < 0) {
		content_w = 0;
	}
	double bar_x = content_x + layout.label_col_w +
		config->column_spacing;
	double percent_x = content_x + content_w - layout.percent_col_w;
	int y = 0;
	int prev_group = -1;
	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_row *row = &state->rows[i];
		int group = row_group(row->kind);
		if (prev_group >= 0) {
			y += group != prev_group ?
				config->section_spacing : config->row_spacing;
		}
		prev_group = group;
		row->y = y;
		row->height = row_h;
		row->label_w = measure_text_width(pango, config->font_desc,
			row->label);
		row->label_prefix_len = 0;
		row->label_prefix_w = 0;
		row->label_suffix_w = 0;
		row->label_indent = 0;
		row->label_avail_w = layout.label_col_w;
		int indent_levels = row_indent_levels(row);
		if (indent_levels > 0) {
			row->label_indent =
				(int)(layout.cell_w * 2.0 * indent_levels + 0.5);
		}
		static const char label_sep[] = " \xE2\x80\x94 ";
		const char *sep = strstr(row->label, label_sep);
		if (sep != NULL) {
			const char *suffix = sep + strlen(label_sep);
			if (suffix[0] != '\0') {
				row->label_prefix_len =
					(int)(suffix - row->label);
				row->label_prefix_w = measure_text_width_n(
					pango, config->font_desc, row->label,
					row->label_prefix_len);
				row->label_suffix_w = measure_text_width(
					pango, config->font_desc, suffix);
			}
		}
		row->bar_x = bar_x;
		row->bar_w = layout.bar_w;
		row->percent_x = percent_x;
		row->percent_w = layout.percent_col_w;
		for (int b = 0; b < VL_MEDIA_BUTTON_COUNT; b++) {
			row->media_buttons[b] = (struct vlmx_rect){0};
		}
		if (row_media_visible(state, row)) {
			double gap = 4.0;
			double button = layout.line_h;
			double controls_w = VL_MEDIA_BUTTON_COUNT * button +
				(VL_MEDIA_BUTTON_COUNT - 1) * gap;
			double max_controls = content_w -
				layout.percent_col_w - config->column_spacing;
			if (max_controls < 0) {
				max_controls = 0;
			}
			if (controls_w > max_controls) {
				button = (max_controls -
					(VL_MEDIA_BUTTON_COUNT - 1) * gap) /
					VL_MEDIA_BUTTON_COUNT;
				if (button < 0) {
					button = 0;
				}
				controls_w = VL_MEDIA_BUTTON_COUNT * button +
					(VL_MEDIA_BUTTON_COUNT - 1) * gap;
			}
			if (button >= 4.0) {
				double start = content_x + content_w - controls_w;
				for (int b = 0; b < VL_MEDIA_BUTTON_COUNT; b++) {
					row->media_buttons[b] =
						(struct vlmx_rect){
						.x = start + b * (button + gap),
						.y = config->row_padding.top,
						.w = button,
						.h = layout.line_h,
					};
				}
				row->percent_x = start - config->column_spacing -
					layout.percent_col_w;
				if (row->percent_x < content_x) {
					row->percent_x = content_x;
				}
				double max_label = row->percent_x -
					config->column_spacing - content_x;
				if (max_label < 0) {
					max_label = 0;
				}
				if (row->label_avail_w > max_label) {
					row->label_avail_w = max_label;
				}
				double max_bar = row->percent_x -
					config->column_spacing - bar_x;
				if (max_bar < 0) {
					max_bar = 0;
				}
				if (row->bar_w > max_bar) {
					row->bar_w = max_bar;
				}
			}
		}
		y += row_h;
	}
	state->layout = layout;
}

static void draw_label(cairo_t *cairo, PangoContext *pango,
		struct vlmx_config *config, const struct vlmx_row *row,
		double x, double y, double width, double row_h,
		uint32_t color, bool reveal, bool prefix_reveal,
		double scroll_offset) {
	PangoLayout *layout = pango_layout_new(pango);
	pango_layout_set_font_description(layout, config->font_desc);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	set_source_color(cairo, color);

	if (prefix_reveal) {
		int prefix_len = row->label_prefix_len;
		pango_layout_set_text(layout, row->label, prefix_len);
		int text_h = 0;
		pango_layout_get_pixel_size(layout, NULL, &text_h);
		int draw_y = (int)floor(y + (row_h - text_h) / 2.0 + 0.5);
		cairo_move_to(cairo, floor(x + 0.5), draw_y);
		pango_cairo_show_layout(cairo, layout);

		pango_layout_set_text(layout, row->label + prefix_len, -1);
		pango_layout_get_pixel_size(layout, NULL, &text_h);
		draw_y = (int)floor(y + (row_h - text_h) / 2.0 + 0.5);
		double viewport_x = x + row->label_prefix_w;
		double viewport_w = width - row->label_prefix_w;
		cairo_save(cairo);
		cairo_rectangle(cairo, viewport_x, y, viewport_w, row_h);
		cairo_clip(cairo);
		cairo_move_to(cairo, floor(viewport_x + 0.5) - scroll_offset,
			draw_y);
		pango_cairo_show_layout(cairo, layout);
		cairo_restore(cairo);
		g_object_unref(layout);
		return;
	}

	pango_layout_set_text(layout, row->label, -1);
	if (!reveal) {
		pango_layout_set_width(layout, (int)(width * PANGO_SCALE));
		pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	}
	int text_h = 0;
	pango_layout_get_pixel_size(layout, NULL, &text_h);
	double draw_y = floor(y + (row_h - text_h) / 2.0 + 0.5);
	if (reveal) {
		cairo_save(cairo);
		cairo_rectangle(cairo, x, y, width, row_h);
		cairo_clip(cairo);
		cairo_move_to(cairo, floor(x + 0.5) - scroll_offset, draw_y);
		pango_cairo_show_layout(cairo, layout);
		cairo_restore(cairo);
	} else {
		cairo_move_to(cairo, floor(x + 0.5), draw_y);
		pango_cairo_show_layout(cairo, layout);
	}
	g_object_unref(layout);
}

static void draw_percent(cairo_t *cairo, PangoContext *pango,
		struct vlmx_config *config, const char *text, double column_x,
		double column_w, double y, double row_h, uint32_t color) {
	PangoLayout *layout = pango_layout_new(pango);
	pango_layout_set_font_description(layout, config->font_desc);
	pango_layout_set_text(layout, text, -1);
	int text_w = 0, text_h = 0;
	pango_layout_get_pixel_size(layout, &text_w, &text_h);
	set_source_color(cairo, color);
	double x = column_x + column_w - text_w;
	cairo_move_to(cairo, floor(x + 0.5),
		floor(y + (row_h - text_h) / 2.0 + 0.5));
	pango_cairo_show_layout(cairo, layout);
	g_object_unref(layout);
}

static void draw_bar(cairo_t *cairo, struct vlmx_config *config,
		const struct vlmx_row *row, double x, double y, double bar_w,
		double row_h) {
	if (!config->show_bar || bar_w <= 0 || config->bar_height <= 0) {
		return;
	}
	int max_volume = config_max_volume_for_kind(config, row->kind);
	double fraction = (double)row->volume / (double)max_volume;
	if (fraction < 0) {
		fraction = 0;
	}
	if (fraction > 1) {
		fraction = 1;
	}

	int border_n = config_bar_border_size(config);
	double inner_w = bar_w - 2.0 * border_n;
	double inner_h = config->bar_height;
	double outer_h = inner_h + 2.0 * border_n;
	if (inner_w <= 0) {
		return;
	}

	double bar_x = floor(x + 0.5);
	double bar_y = floor(y + (row_h - outer_h) / 2.0 + 0.5);
	double inner_x = bar_x + border_n;
	double inner_y = bar_y + border_n;

	double inner_radius = min_double(inner_w, inner_h) / 2.0;
	if (config->bar_radius < inner_radius) {
		inner_radius = config->bar_radius;
	}
	if (inner_radius < 0) {
		inner_radius = 0;
	}
	double outer_radius = inner_radius + border_n;

	fill_rounded_uniform(cairo, inner_x, inner_y, inner_w, inner_h,
		inner_radius, config->bar_empty_color);

	double fill_w = inner_w * fraction;
	if (fill_w > 0) {
		cairo_save(cairo);
		rounded_rect_uniform(cairo, inner_x, inner_y, inner_w, inner_h,
			inner_radius);
		cairo_clip(cairo);
		double fill_radius = inner_radius;
		if (fraction < 1.0 && fill_radius > fill_w / 4.0) {
			fill_radius = fill_w / 4.0;
		}
		rounded_rect_uniform(cairo, inner_x, inner_y, fill_w, inner_h,
			fill_radius);
		set_source_color(cairo, row->mute ?
			config->muted_color : config->bar_fill_color);
		cairo_fill(cairo);
		cairo_restore(cairo);
	}

	fill_rounded_border(cairo, bar_x, bar_y, bar_w, outer_h,
		outer_radius, border_n, config->bar_border_color);
}

static void draw_media_icon(cairo_t *cairo, int button, bool playing,
		double cx, double cy, double size, uint32_t color) {
	set_source_color(cairo, color);
	double half = floor(size * 0.37);
	double bar_w = floor(size * 0.14);
	if (bar_w < 2.0) {
		bar_w = 2.0;
	}
	double bar_h = floor(size * 0.74);
	if (button == VL_MEDIA_PREVIOUS || button == VL_MEDIA_NEXT) {
		bool previous = button == VL_MEDIA_PREVIOUS;
		double bar_x = previous ? floor(cx - size * 0.44) :
			floor(cx + size * 0.44 - bar_w);
		double bar_y = floor(cy - bar_h / 2.0);
		cairo_rectangle(cairo, bar_x, bar_y, bar_w, bar_h);
		cairo_fill(cairo);
		double tip_x = previous ? floor(cx - size * 0.20) :
			floor(cx + size * 0.20);
		double base_x = previous ? floor(cx + size * 0.42) :
			floor(cx - size * 0.42);
		double center_y = floor(cy) + 0.5;
		cairo_move_to(cairo, tip_x, center_y);
		cairo_line_to(cairo, base_x, center_y - half);
		cairo_line_to(cairo, base_x, center_y + half);
		cairo_close_path(cairo);
		cairo_fill(cairo);
	} else if (button == VL_MEDIA_PLAY_PAUSE && !playing) {
		double center_y = floor(cy) + 0.5;
		double base_x = floor(cx - size * 0.30);
		double tip_x = floor(cx + size * 0.42);
		cairo_move_to(cairo, base_x, center_y - half);
		cairo_line_to(cairo, tip_x, center_y);
		cairo_line_to(cairo, base_x, center_y + half);
		cairo_close_path(cairo);
		cairo_fill(cairo);
	} else {
		double gap = floor(size * 0.22);
		if (gap < 2.0) {
			gap = 2.0;
		}
		double total = 2.0 * bar_w + gap;
		double left = floor(cx - total / 2.0);
		double bar_y = floor(cy - bar_h / 2.0);
		cairo_rectangle(cairo, left, bar_y, bar_w, bar_h);
		cairo_rectangle(cairo, left + bar_w + gap, bar_y, bar_w,
			bar_h);
		cairo_fill(cairo);
	}
}

static void draw_row_media_controls(cairo_t *cairo,
		struct vlmx_state *state, const struct vlmx_row *row,
		double row_y, bool has_player, bool playing) {
	struct vlmx_config *config = &state->config;
	struct vlmx_key key = vlmx_row_key(row);
	uint32_t normal_text = config->row_text_color_set ?
		config->row_text_color : config->text_color;
	uint32_t icon_color = has_player ? normal_text : config->muted_color;
	for (int i = 0; i < VL_MEDIA_BUTTON_COUNT; i++) {
		const struct vlmx_rect *rect = &row->media_buttons[i];
		if (rect->w <= 0 || rect->h <= 0) {
			continue;
		}
		double x = rect->x;
		double y = row_y + rect->y;
		if ((config->row_background_color & 0xFF) != 0) {
			fill_rounded_uniform(cairo, x, y, rect->w, rect->h,
				ROW_RADIUS, config->row_background_color);
		}
		bool pressed = vlmx_key_eq(key, state->media_pressed) &&
			state->media_pressed_button == i;
		bool hovered = vlmx_key_eq(key, state->media_hovered) &&
			state->media_hovered_button == i;
		if (pressed) {
			fill_rounded_uniform(cairo, x, y, rect->w, rect->h,
				ROW_RADIUS, config->selected_color);
		} else if (hovered) {
			fill_rounded_uniform(cairo, x, y, rect->w, rect->h,
				ROW_RADIUS, config->hover_color);
		}
		fill_rounded_border(cairo, x, y, rect->w, rect->h,
			ROW_RADIUS, config->row_border_size,
			config->row_border_color);
	}
	for (int i = 0; i < VL_MEDIA_BUTTON_COUNT; i++) {
		const struct vlmx_rect *rect = &row->media_buttons[i];
		if (rect->w <= 0 || rect->h <= 0) {
			continue;
		}
		double size = floor(rect->h * 0.62);
		if (size > rect->w - 4.0) {
			size = rect->w - 4.0;
		}
		if (size < 6.0 && rect->h > 4.0) {
			size = rect->h - 4.0;
		}
		if (size <= 0) {
			continue;
		}
		double cx = floor(rect->x + rect->w / 2.0) + 0.5;
		double cy = floor(row_y + rect->y + rect->h / 2.0) + 0.5;
		draw_media_icon(cairo, i, playing, cx, cy, size, icon_color);
	}
}

static uint32_t border_group_id(const struct vlmx_row *row, bool outer) {
	return outer ? row->container_id : row->group_id;
}

static void draw_group_containers(cairo_t *cairo,
		struct vlmx_state *state, bool borders, bool outer) {
	struct vlmx_layout *layout = &state->layout;
	struct vlmx_config *config = &state->config;
	for (size_t i = 0; i < state->row_count; i++) {
		uint32_t group_id = border_group_id(&state->rows[i], outer);
		if (group_id == 0) {
			continue;
		}
		if (!outer && !borders && state->rows[i].container_id != 0) {
			continue;
		}
		if (i > 0 && border_group_id(&state->rows[i - 1], outer) ==
				group_id) {
			continue;
		}
		size_t last = i;
		while (last + 1 < state->row_count &&
				border_group_id(&state->rows[last + 1], outer) ==
				group_id) {
			last++;
		}
		double top = layout->inner_y + state->rows[i].y -
			state->scroll_offset;
		double bottom = layout->inner_y + state->rows[last].y +
			state->rows[last].height - state->scroll_offset;
		double height = bottom - top;
		if (height <= 0) {
			continue;
		}
		if (borders) {
			fill_rounded_border(cairo, layout->inner_x, top,
				layout->inner_w, height, ROW_RADIUS,
				config->row_border_size,
				config->row_border_color);
		} else if ((config->row_background_color & 0xFF) != 0) {
			fill_rounded_uniform(cairo, layout->inner_x, top,
				layout->inner_w, height, ROW_RADIUS,
				config->row_background_color);
		}
	}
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
	configure_text(cairo, pango);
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

	size_t scroll_idx = SIZE_MAX;
	bool scroll_prefix_mode = false;
	int scroll_max = 0;
	for (int pass = 0; pass < 2 && scroll_idx == SIZE_MAX; pass++) {
		for (size_t i = 0; i < state->row_count; i++) {
			struct vlmx_row *row = &state->rows[i];
			if (pass == 0 && !row_hovered(state, row)) {
				continue;
			}
			if (pass == 1 && !row_selected(state, row)) {
				continue;
			}
			bool prefix_mode = false;
			int max_offset = 0;
			double label_avail = row->label_avail_w -
				row->label_indent;
			if (label_avail < 0) {
				label_avail = 0;
			}
			if (row->label_prefix_len > 0 &&
					row->label_prefix_w > 0 &&
					row->label_prefix_w < label_avail) {
				double avail = label_avail -
					row->label_prefix_w;
				if (row->label_suffix_w > avail) {
					prefix_mode = true;
					max_offset = (int)ceil(
						row->label_suffix_w - avail);
				}
			} else if (row->label_w > label_avail) {
				max_offset = (int)ceil(row->label_w -
					label_avail);
			}
			if (max_offset > 0) {
				scroll_idx = i;
				scroll_prefix_mode = prefix_mode;
				scroll_max = max_offset;
				break;
			}
		}
	}

	if (scroll_idx == SIZE_MAX) {
		state->label_scroll_active = false;
		state->label_scroll_key = vlmx_key_none();
		state->label_scroll_width = 0;
		state->label_scroll_max = 0;
		state->label_scroll_offset = 0;
	} else {
		struct vlmx_row *scroll_row = &state->rows[scroll_idx];
		struct vlmx_key target = vlmx_row_key(scroll_row);
		uint64_t now = vlmx_now_ms();
		if (!vlmx_key_eq(target, state->label_scroll_key) ||
				state->label_scroll_width != scroll_row->label_w ||
				state->label_scroll_max != scroll_max) {
			state->label_scroll_key = target;
			state->label_scroll_width = scroll_row->label_w;
			state->label_scroll_max = scroll_max;
			state->label_scroll_offset = 0;
			state->label_scroll_dir = 1;
			state->label_scroll_hold =
				VLMX_LABEL_SCROLL_START_HOLD;
			state->label_scroll_next_ms = now +
				VLMX_LABEL_SCROLL_STEP_MS;
		}
		state->label_scroll_active = true;
	}
	double label_scroll_offset = state->label_scroll_active ?
		state->label_scroll_offset : 0;

	double view_top = layout->inner_y;
	double view_bottom = layout->inner_y + layout->inner_h;
	cairo_save(cairo);
	cairo_rectangle(cairo, layout->inner_x, view_top,
		layout->inner_w, layout->inner_h);
	cairo_clip(cairo);

	draw_group_containers(cairo, state, false, true);
	draw_group_containers(cairo, state, false, false);

	// Draw highlights first so text sits on top of them.
	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_row *row = &state->rows[i];
		if (row->kind == VL_ROW_MESSAGE || row->held) {
			continue;
		}
		double y = view_top + row->y - state->scroll_offset;
		double row_h = row->height;
		if (y + row_h < view_top || y > view_bottom) {
			continue;
		}
		bool grouped = row->group_id != 0 || row->container_id != 0;
		if (!grouped && (config->row_background_color & 0xFF) != 0) {
			fill_rounded_uniform(cairo, layout->inner_x, y,
				layout->inner_w, row_h, ROW_RADIUS,
				config->row_background_color);
		}
		if (row_selected(state, row)) {
			fill_rounded_uniform(cairo, layout->inner_x, y,
				layout->inner_w, row_h, ROW_RADIUS,
				config->selected_color);
		}
		if (row_hovered(state, row)) {
			fill_rounded_uniform(cairo, layout->inner_x, y,
				layout->inner_w, row_h, ROW_RADIUS,
				config->hover_color);
		}
		if (!grouped) {
			fill_rounded_border(cairo, layout->inner_x, y,
				layout->inner_w, row_h, ROW_RADIUS,
				config->row_border_size,
				config->row_border_color);
		}
	}

	draw_group_containers(cairo, state, true, true);
	draw_group_containers(cairo, state, true, false);

	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_row *row = &state->rows[i];
		double y = view_top + row->y - state->scroll_offset;
		if (y + row->height < view_top || y > view_bottom) {
			continue;
		}
		double content_y = y + config->row_padding.top;
		int content_x = layout->inner_x + config->row_padding.left;
		bool message = row->kind == VL_ROW_MESSAGE;
		bool held = row->held;
		uint32_t normal_text = config->row_text_color_set ?
			config->row_text_color : config->text_color;
		uint32_t text_color;
		if (message || held || row->mute) {
			text_color = config->muted_color;
		} else {
			text_color = normal_text;
		}
		bool reveal = i == scroll_idx;
		double label_x = content_x + row->label_indent;
		double label_w = row->label_avail_w - row->label_indent;
		if (label_w < 0) {
			label_w = 0;
		}
		draw_label(cairo, pango, config, row, label_x,
			content_y, label_w, layout->line_h,
			text_color, reveal,
			reveal && scroll_prefix_mode,
			reveal ? label_scroll_offset : 0);
		if (message) {
			continue;
		}
		if (!held) {
			draw_bar(cairo, config, row, row->bar_x, content_y, row->bar_w,
				layout->line_h);
		}

		char percent[64];
		if (held) {
			snprintf(percent, sizeof(percent), "PAUSED");
		} else if (row->mute) {
			snprintf(percent, sizeof(percent), "%s",
				config->mute_text);
		} else {
			snprintf(percent, sizeof(percent), "%d%s", row->volume,
				config->percent_suffix);
		}
		draw_percent(cairo, pango, config, percent, row->percent_x,
			row->percent_w, content_y, layout->line_h, text_color);
		if (row_media_visible(state, row) && !held) {
			bool has_player = false;
			bool playing = false;
			media_target_status(state->media, &row->media_target,
				&has_player, &playing);
			draw_row_media_controls(cairo, state, row, y, has_player,
				playing);
		}
	}

	cairo_restore(cairo);
}

void render_backdrop(struct vlmx_surface *surface) {
	struct vlmx_pool_buffer *buffer = surface->current_buffer;
	cairo_t *cairo = buffer->cairo;
	cairo_save(cairo);
	cairo_set_operator(cairo, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cairo, 0, 0, 0, 0);
	cairo_paint(cairo);
	cairo_restore(cairo);
}

bool row_at(struct vlmx_state *state, double x, double y, size_t *out_idx) {
	struct vlmx_layout *layout = &state->layout;
	double view_top = layout->inner_y;
	double view_bottom = layout->inner_y + layout->inner_h;
	if (x < layout->inner_x || x >= layout->inner_x + layout->inner_w ||
			y < view_top || y >= view_bottom) {
		return false;
	}
	for (size_t i = 0; i < state->row_count; i++) {
		struct vlmx_row *row = &state->rows[i];
		double row_y = view_top + row->y - state->scroll_offset;
		double row_h = row->height;
		if (y >= row_y && y < row_y + row_h) {
			if (out_idx != NULL) {
				*out_idx = i;
			}
			return true;
		}
	}
	return false;
}

bool media_button_at(struct vlmx_state *state, double x, double y,
		struct vlmx_key *out_key, int *out_button) {
	struct vlmx_layout *layout = &state->layout;
	if (!state->config.show_media_controls ||
			x < layout->inner_x ||
			x >= layout->inner_x + layout->inner_w ||
			y < layout->inner_y ||
			y >= layout->inner_y + layout->inner_h) {
		return false;
	}
	for (size_t r = 0; r < state->row_count; r++) {
		struct vlmx_row *row = &state->rows[r];
		if (row->held) {
			continue;
		}
		double row_y = layout->inner_y + row->y - state->scroll_offset;
		for (int i = 0; i < VL_MEDIA_BUTTON_COUNT; i++) {
			struct vlmx_rect *rect = &row->media_buttons[i];
			double rect_y = row_y + rect->y;
			if (rect->w > 0 && rect->h > 0 &&
					x >= rect->x && x < rect->x + rect->w &&
					y >= rect_y && y < rect_y + rect->h) {
				if (out_key != NULL) {
					*out_key = vlmx_row_key(row);
				}
				if (out_button != NULL) {
					*out_button = i;
				}
				return true;
			}
		}
	}
	return false;
}
