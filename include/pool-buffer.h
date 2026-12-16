#ifndef VLMX_POOL_BUFFER_H
#define VLMX_POOL_BUFFER_H

#include <cairo/cairo.h>
#include <pango/pangocairo.h>
#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>

struct vlmx_pool_buffer {
	struct wl_buffer *buffer;
	cairo_surface_t *surface;
	cairo_t *cairo;
	PangoContext *pango;
	uint32_t width, height;
	void *data;
	size_t size;
	bool busy;
};

struct vlmx_pool_buffer *vlmx_get_next_buffer(struct wl_shm *shm,
	struct vlmx_pool_buffer pool[static 2], uint32_t width, uint32_t height);
void vlmx_finish_buffer(struct vlmx_pool_buffer *buffer);

#endif
