#include <ctype.h>
#include <errno.h>
#include <glob.h>
#include <libgen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "config.h"

static char *trim(char *s) {
	while (isspace((unsigned char)*s)) {
		s++;
	}
	char *end = s + strlen(s);
	while (end > s && isspace((unsigned char)end[-1])) {
		end--;
	}
	*end = '\0';
	return s;
}

static bool parse_bool(const char *s, bool *out) {
	if (strcasecmp(s, "1") == 0 || strcasecmp(s, "true") == 0 ||
			strcasecmp(s, "yes") == 0 || strcasecmp(s, "on") == 0) {
		*out = true;
		return true;
	}
	if (strcasecmp(s, "0") == 0 || strcasecmp(s, "false") == 0 ||
			strcasecmp(s, "no") == 0 || strcasecmp(s, "off") == 0) {
		*out = false;
		return true;
	}
	return false;
}

static bool parse_int_val(const char *s, int *out) {
	while (isspace((unsigned char)*s)) {
		s++;
	}
	if (*s == '\0') {
		return false;
	}
	errno = 0;
	char *end;
	long parsed = strtol(s, &end, 10);
	while (isspace((unsigned char)*end)) {
		end++;
	}
	if (errno != 0 || end[0] != '\0' || parsed < -100000 || parsed > 100000) {
		return false;
	}
	*out = (int)parsed;
	return true;
}

static bool parse_int_ge(const char *s, int *out, int min, int max) {
	int parsed;
	if (!parse_int_val(s, &parsed)) {
		return false;
	}
	if (parsed < min || parsed > max) {
		return false;
	}
	*out = parsed;
	return true;
}

static bool parse_color(const char *s, uint32_t *out) {
	if (s[0] != '#') {
		return false;
	}
	s++;
	size_t len = strlen(s);
	if (len != 6 && len != 8) {
		return false;
	}
	errno = 0;
	char *end;
	unsigned long value = strtoul(s, &end, 16);
	if (errno != 0 || end[0] != '\0') {
		return false;
	}
	if (len == 6) {
		value = (value << 8) | 0xFF;
	}
	*out = (uint32_t)value;
	return true;
}

static bool parse_directional(const char *s, struct vlmx_directional *out) {
	char *copy = strdup(s);
	if (copy == NULL) {
		return false;
	}
	int values[4] = {0};
	int count = 0;
	char *saveptr = NULL;
	bool valid = true;
	char *token = strtok_r(copy, ",", &saveptr);
	while (valid && token != NULL && count < 4) {
		char *t = trim(token);
		if (!parse_int_ge(t, &values[count], 0, 100000)) {
			valid = false;
			break;
		}
		count++;
		token = strtok_r(NULL, ",", &saveptr);
	}
	if (valid && token != NULL && *trim(token) != '\0') {
		valid = false;
	}
	free(copy);
	if (!valid || count == 0) {
		return false;
	}
	switch (count) {
	case 1:
		out->top = out->right = out->bottom = out->left = values[0];
		break;
	case 2:
		out->top = out->bottom = values[0];
		out->right = out->left = values[1];
		break;
	case 3:
		out->top = values[0];
		out->right = out->left = values[1];
		out->bottom = values[2];
		break;
	default:
		out->top = values[0];
		out->right = values[1];
		out->bottom = values[2];
		out->left = values[3];
		break;
	}
	return true;
}

struct vlmx_named_value {
	const char *name;
	uint32_t value;
};

static const struct vlmx_named_value layer_values[] = {
	{"background", ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND},
	{"bottom", ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM},
	{"top", ZWLR_LAYER_SHELL_V1_LAYER_TOP},
	{"overlay", ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY},
};

static const struct vlmx_named_value anchor_values[] = {
	{"top-right", ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT},
	{"top-center", ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP},
	{"top-left", ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT},
	{"bottom-right", ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT},
	{"bottom-center", ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM},
	{"bottom-left", ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT},
	{"center-right", ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT},
	{"center-left", ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT},
	{"center", 0},
};

static bool parse_named_value(const char *s,
		const struct vlmx_named_value *values, size_t count,
		uint32_t *out) {
	for (size_t i = 0; i < count; i++) {
		if (strcmp(s, values[i].name) == 0) {
			*out = values[i].value;
			return true;
		}
	}
	return false;
}

static bool set_string(char **dst, const char *value) {
	char *copy = strdup(value);
	if (copy == NULL) {
		return false;
	}
	free(*dst);
	*dst = copy;
	return true;
}

void config_init_defaults(struct vlmx_config *config) {
	memset(config, 0, sizeof(*config));

	config->font = strdup("monospace 11");
	config->font_desc = pango_font_description_from_string(config->font);

	config->padding = (struct vlmx_directional){12, 16, 12, 16};
	config->margin = (struct vlmx_directional){8, 8, 8, 8};
	config->border_size = 1;
	config->border_radius = (struct vlmx_directional){8, 8, 8, 8};

	config->background_color = 0x222B30F2;
	config->border_color = 0x3E474CFF;
	config->text_color = 0xBDE6FBFF;
	config->row_text_color = 0xBDE6FBFF;
	config->bar_fill_color = 0xADD3E7FF;
	config->bar_empty_color = 0x1D262BFF;
	config->muted_color = 0x718A96FF;
	config->hover_color = 0xADD3E726;
	config->selected_color = 0xADD3E740;

	config->show_bar = true;
	config->show_media_controls = true;
	config->bar_width = 180;
	config->bar_height = 8;
	config->bar_radius = 2;
	config->bar_border_size = 1;
	config->row_border_size = 1;
	config->label_width = 15;
	config->auto_label_width = false;
	config->row_spacing = 2;
	config->section_spacing = 10;
	config->percent_suffix = strdup("");
	config->mute_text = strdup("MUTE");

	config->sink_label = strdup("VOLUME");
	config->source_label = strdup("Microphone");

	config->volume_step = 5;
	config->scroll_step = 40;
	config->max_volume_sink = 100;
	config->max_volume_streams = 100;
	config->max_volume_source = 100;

	config->close_on_click_outside = true;
	config->show_sink = true;
	config->show_streams = true;
	config->group_streams = true;
	config->show_source = true;
	config->show_source_streams = true;
	config->wheel_adjusts_volume = true;
	config->keybinds = true;
	config->stream_hold_ms = 1500;
	config->timeout_ms = 0;

	config->output = strdup("");
	config->layer = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY;
}

void config_finish(struct vlmx_config *config) {
	if (config->font_desc != NULL) {
		pango_font_description_free(config->font_desc);
	}
	free(config->font);
	free(config->percent_suffix);
	free(config->mute_text);
	free(config->sink_label);
	free(config->source_label);
	free(config->output);
	memset(config, 0, sizeof(*config));
}

#define CONFIG_STRING_OPT(key, field) \
	if (strcmp(name, key) == 0) return set_string(&config->field, value);
#define CONFIG_BOOL_OPT(key, field) \
	if (strcmp(name, key) == 0) return parse_bool(value, &config->field);
#define CONFIG_INT_OPT(key, field, min, max) \
	if (strcmp(name, key) == 0) \
		return parse_int_ge(value, &config->field, min, max);
#define CONFIG_COLOR_OPT(key, field) \
	if (strcmp(name, key) == 0) return parse_color(value, &config->field);
#define CONFIG_DIRECTIONAL_OPT(key, field) \
	if (strcmp(name, key) == 0) \
		return parse_directional(value, &config->field);

bool config_apply_option(struct vlmx_config *config, const char *name,
		const char *value) {
	if (strcmp(name, "font") == 0) {
		PangoFontDescription *desc = pango_font_description_from_string(value);
		if (desc == NULL || pango_font_description_get_size(desc) <= 0) {
			if (desc != NULL) {
				pango_font_description_free(desc);
			}
			return false;
		}
		if (!set_string(&config->font, value)) {
			pango_font_description_free(desc);
			return false;
		}
		pango_font_description_free(config->font_desc);
		config->font_desc = desc;
		return true;
	}
	CONFIG_INT_OPT("width", width, 0, 10000);
	CONFIG_INT_OPT("max-height", max_height, 0, 10000);
	CONFIG_DIRECTIONAL_OPT("padding", padding);
	CONFIG_DIRECTIONAL_OPT("margin", margin);
	CONFIG_INT_OPT("border-size", border_size, 0, 1000);
	CONFIG_DIRECTIONAL_OPT("border-radius", border_radius);
	CONFIG_COLOR_OPT("background-color", background_color);
	CONFIG_COLOR_OPT("border-color", border_color);
	CONFIG_COLOR_OPT("text-color", text_color);
	CONFIG_COLOR_OPT("row-background-color", row_background_color);
	if (strcmp(name, "row-text-color") == 0) {
		if (!parse_color(value, &config->row_text_color)) {
			return false;
		}
		config->row_text_color_set = true;
		return true;
	}
	CONFIG_COLOR_OPT("row-border-color", row_border_color);
	CONFIG_COLOR_OPT("bar-fill-color", bar_fill_color);
	CONFIG_COLOR_OPT("bar-empty-color", bar_empty_color);
	CONFIG_COLOR_OPT("bar-border-color", bar_border_color);
	CONFIG_COLOR_OPT("muted-color", muted_color);
	CONFIG_COLOR_OPT("hover-color", hover_color);
	CONFIG_COLOR_OPT("selected-color", selected_color);
	CONFIG_BOOL_OPT("show-bar", show_bar);
	CONFIG_BOOL_OPT("show-media-controls", show_media_controls);
	CONFIG_INT_OPT("bar-width", bar_width, 1, 10000);
	CONFIG_INT_OPT("bar-height", bar_height, 1, 1000);
	CONFIG_INT_OPT("bar-radius", bar_radius, 0, 1000);
	CONFIG_INT_OPT("bar-border-size", bar_border_size, 0, 1000);
	CONFIG_DIRECTIONAL_OPT("row-padding", row_padding);
	CONFIG_INT_OPT("row-border-size", row_border_size, 0, 1000);
	CONFIG_INT_OPT("label-width", label_width, 1, 100);
	CONFIG_INT_OPT("long-label-width", long_label_width, 0, 100);
	CONFIG_BOOL_OPT("auto-label-width", auto_label_width);
	CONFIG_INT_OPT("active-label-width", long_label_width, 0, 100);
	CONFIG_INT_OPT("column-spacing", column_spacing, 0, 10000);
	CONFIG_INT_OPT("row-spacing", row_spacing, 0, 1000);
	CONFIG_INT_OPT("section-spacing", section_spacing, 0, 1000);
	CONFIG_STRING_OPT("percent-suffix", percent_suffix);
	if (strcmp(name, "mute-text") == 0) {
		return value[0] != '\0' && set_string(&config->mute_text, value);
	}
	CONFIG_STRING_OPT("sink-label", sink_label);
	CONFIG_STRING_OPT("source-label", source_label);
	CONFIG_INT_OPT("volume-step", volume_step, 1, 100);
	CONFIG_INT_OPT("scroll-step", scroll_step, 1, 10000);
	CONFIG_INT_OPT("max-volume-sink", max_volume_sink, 1, 1000);
	CONFIG_INT_OPT("max-volume-streams", max_volume_streams, 1, 1000);
	CONFIG_INT_OPT("max-volume-source", max_volume_source, 1, 1000);
	CONFIG_BOOL_OPT("close-on-click-outside", close_on_click_outside);
	CONFIG_BOOL_OPT("show-sink", show_sink);
	CONFIG_BOOL_OPT("show-streams", show_streams);
	CONFIG_BOOL_OPT("group-streams", group_streams);
	CONFIG_BOOL_OPT("show-source", show_source);
	CONFIG_BOOL_OPT("show-source-streams", show_source_streams);
	CONFIG_BOOL_OPT("wheel-adjusts-volume", wheel_adjusts_volume);
	CONFIG_BOOL_OPT("keybinds", keybinds);
	CONFIG_INT_OPT("stream-hold-ms", stream_hold_ms, 0, 60000);
	CONFIG_INT_OPT("timeout", timeout_ms, 0, 100000);
	CONFIG_STRING_OPT("output", output);
	if (strcmp(name, "layer") == 0) {
		return parse_named_value(value, layer_values,
			sizeof(layer_values) / sizeof(layer_values[0]),
			&config->layer);
	}
	if (strcmp(name, "anchor") == 0) {
		return parse_named_value(value, anchor_values,
			sizeof(anchor_values) / sizeof(anchor_values[0]),
			&config->anchor);
	}
	return false;
}

#undef CONFIG_STRING_OPT
#undef CONFIG_BOOL_OPT
#undef CONFIG_INT_OPT
#undef CONFIG_COLOR_OPT
#undef CONFIG_DIRECTIONAL_OPT

bool config_apply_overrides(struct vlmx_config *config,
		const struct vlmx_config_override *overrides, size_t count) {
	for (size_t i = 0; i < count; i++) {
		if (!config_apply_option(config, overrides[i].name,
				overrides[i].value)) {
			return false;
		}
	}
	return true;
}

static bool parse_file(struct vlmx_config *config, const char *path, int depth,
	bool require_root);

static void expand_include_path(const char *base_file, const char *value,
		char **out) {
	char *path = strdup(value);
	if (path == NULL) {
		*out = NULL;
		return;
	}
	if (path[0] == '~' && (path[1] == '/' || path[1] == '\0')) {
		const char *home = getenv("HOME");
		if (home != NULL) {
			size_t len = strlen(home) + strlen(path) + 1;
			char *expanded = malloc(len);
			if (expanded != NULL) {
				snprintf(expanded, len, "%s%s", home, path + 1);
				free(path);
				path = expanded;
			}
		}
	} else if (path[0] != '/') {
		char *copy = strdup(base_file);
		if (copy != NULL) {
			char *dir = dirname(copy);
			size_t len = strlen(dir) + 1 + strlen(path) + 1;
			char *joined = malloc(len);
			if (joined != NULL) {
				snprintf(joined, len, "%s/%s", dir, path);
				free(path);
				path = joined;
			}
			free(copy);
		}
	}
	*out = path;
}

static void handle_include(struct vlmx_config *config, const char *base_file,
		const char *value, int depth) {
	if (depth >= 8) {
		fprintf(stderr, "vlmx: include nesting too deep\n");
		return;
	}
	char *pattern = NULL;
	expand_include_path(base_file, value, &pattern);
	if (pattern == NULL) {
		return;
	}
	glob_t matches;
	int ret = glob(pattern, 0, NULL, &matches);
	if (ret == 0) {
		for (size_t i = 0; i < matches.gl_pathc; i++) {
			parse_file(config, matches.gl_pathv[i], depth + 1, false);
		}
	} else if (ret == GLOB_NOMATCH) {
		fprintf(stderr, "vlmx: include pattern '%s' matched no files\n",
			pattern);
	}
	globfree(&matches);
	free(pattern);
}

static bool parse_file(struct vlmx_config *config, const char *path, int depth,
		bool require_root) {
	FILE *file = fopen(path, "r");
	if (file == NULL) {
		if (depth == 0 && errno == ENOENT && !require_root) {
			return true;
		}
		fprintf(stderr, "vlmx: failed to read config '%s': %s\n", path,
			strerror(errno));
		return false;
	}

	char *line = NULL;
	size_t cap = 0;
	unsigned long line_no = 0;
	while (getline(&line, &cap, file) >= 0) {
		line_no++;
		char *s = trim(line);
		if (s[0] == '\0' || s[0] == '#') {
			continue;
		}
		char *eq = strchr(s, '=');
		if (eq == NULL) {
			fprintf(stderr, "vlmx: %s:%lu: expected key=value\n", path,
				line_no);
			continue;
		}
		*eq = '\0';
		char *name = trim(s);
		char *value = trim(eq + 1);
		if (strcmp(name, "include") == 0) {
			handle_include(config, path, value, depth);
			continue;
		}
		if (!config_apply_option(config, name, value)) {
			fprintf(stderr, "vlmx: %s:%lu: invalid option '%s=%s'\n",
				path, line_no, name, value);
		}
	}
	free(line);
	fclose(file);
	return true;
}

bool config_load_file(struct vlmx_config *config, const char *path) {
	if (path == NULL || path[0] == '\0') {
		return true;
	}
	return parse_file(config, path, 0, false);
}

bool config_load_file_required(struct vlmx_config *config, const char *path) {
	if (path == NULL || path[0] == '\0') {
		return true;
	}
	return parse_file(config, path, 0, true);
}

char *config_expand_path(const char *path) {
	if (path == NULL) {
		return NULL;
	}
	if (path[0] == '~' && (path[1] == '/' || path[1] == '\0')) {
		const char *home = getenv("HOME");
		if (home != NULL) {
			size_t len = strlen(home) + strlen(path) + 1;
			char *expanded = malloc(len);
			if (expanded != NULL) {
				snprintf(expanded, len, "%s%s", home, path + 1);
			}
			return expanded;
		}
	}
	return strdup(path);
}

char *config_default_path(void) {
	const char *config_home = getenv("XDG_CONFIG_HOME");
	char *path = NULL;
	if (config_home != NULL && config_home[0] != '\0') {
		if (asprintf(&path, "%s/vlmx/config", config_home) < 0) {
			return NULL;
		}
		return path;
	}
	const char *home = getenv("HOME");
	if (home == NULL) {
		return NULL;
	}
	if (asprintf(&path, "%s/.config/vlmx/config", home) < 0) {
		return NULL;
	}
	return path;
}

int config_max_volume_for_kind(const struct vlmx_config *config,
		enum vlmx_row_kind kind) {
	int value = 100;
	switch (kind) {
	case VL_ROW_SINK:
		value = config->max_volume_sink;
		break;
	case VL_ROW_STREAM:
	case VL_ROW_STREAM_GROUP:
	case VL_ROW_SOURCE_STREAM:
		value = config->max_volume_streams;
		break;
	case VL_ROW_SOURCE:
		value = config->max_volume_source;
		break;
	case VL_ROW_MESSAGE:
		break;
	}
	return value > 0 ? value : 100;
}

int config_bar_border_size(const struct vlmx_config *config) {
	if ((config->bar_border_color & 0xFF) == 0 || config->bar_border_size <= 0) {
		return 0;
	}
	return config->bar_border_size;
}
