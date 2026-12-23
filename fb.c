/*
 * Copyright 2014 The ChromiumOS Authors
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "util.h"
#include "fb.h"

static bool fb_buf_lock(fb_t *fb, fb_buf_t *buf)
{
	if (buf->lock.count == 0 && buf->handle > 0) {
		buf->lock.map =
			mmap(0, buf->size, PROT_READ | PROT_WRITE,
			     MAP_SHARED, fb->drm->fd, buf->lock.map_offset);
		if (buf->lock.map == MAP_FAILED) {
			LOG(ERROR, "mmap failed");
			return false;
		}
	}

	if (buf->lock.map)
		buf->lock.count++;

	return true;
}

static void fb_buf_unlock(fb_t *fb, fb_buf_t *buf)
{
	if (buf->lock.count > 0)
		buf->lock.count--;
	else
		LOG(ERROR, "buf locking unbalanced");

	if (buf->lock.count == 0 && buf->handle > 0) {
		int32_t ret;
		struct drm_clip_rect clip_rect = {
			0, 0, buf->width, buf->height
		};
		munmap(buf->lock.map, buf->size);
		ret = drmModeDirtyFB(fb->drm->fd, buf->fb_id, &clip_rect, 1);
		if (ret) {
			int loglevel = ERROR;
			/* Do not print "normal" errors by default. */
			if (errno == ENOSYS || errno == EACCES)
				loglevel = DEBUG;
			LOG(loglevel, "drmModeDirtyFB failed: %d %m", errno);
		}
	}
}

static int fb_buffer_ensure(fb_t *fb, drm_output_t *output)
{
	struct drm_mode_create_dumb create_dumb;
	struct drm_mode_destroy_dumb destroy_dumb;
	fb_buf_t *buf;
	uint32_t fb_id;
	int ret;

	fb_for_each_buf(fb, tmp)
		if (tmp->rotation == output->rotation)
			return 0;

	buf = &fb->bufs[fb->count_bufs];

	memset(&create_dumb, 0, sizeof (create_dumb));
	create_dumb.bpp = 32;

	drm_for_each_output(fb->drm, tmp) {
		if (tmp->rotation != output->rotation)
			continue;

		create_dumb.width = MAX(create_dumb.width, tmp->mode.hdisplay);
		create_dumb.height = MAX(create_dumb.height,
					 tmp->mode.vdisplay);
	}

	ret = drmIoctl(fb->drm->fd, DRM_IOCTL_MODE_CREATE_DUMB, &create_dumb);
	if (ret) {
		LOG(ERROR, "CREATE_DUMB failed");
		return ret;
	}

	struct drm_mode_map_dumb map_dumb = {0};
	map_dumb.handle = create_dumb.handle;
	ret = drmIoctl(fb->drm->fd, DRM_IOCTL_MODE_MAP_DUMB, &map_dumb);
	if (ret) {
		LOG(ERROR, "MAP_DUMB failed");
		goto destroy_buffer;
	}

	uint32_t handles[4] = {0};
	uint32_t pitches[4] = {0};
	uint32_t offsets[4] = {0};
	handles[0] = create_dumb.handle;
	pitches[0] = create_dumb.pitch;

	ret = drmModeAddFB2(fb->drm->fd, create_dumb.width, create_dumb.height,
			    DRM_FORMAT_XRGB8888, handles,
			    pitches, offsets, &fb_id, 0);
	if (ret) {
		LOG(ERROR, "drmModeAddFB2 failed");
		goto destroy_buffer;
	}

	buf->rotation = output->rotation;
	buf->width = create_dumb.width;
	buf->height = create_dumb.height;
	buf->pitch = create_dumb.pitch;
	buf->size = create_dumb.size;
	buf->handle = create_dumb.handle;
	buf->fb_id = fb_id;
	buf->lock.map_offset = map_dumb.offset;

	switch (buf->rotation) {
		case DRM_ROTATION_90:
			buf->src_width = fb->height;
			buf->src_height = fb->width;

			buf->m[0][0] = 0;
			buf->m[0][1] = -1;
			buf->m[0][2] = buf->src_width - 1;

			buf->m[1][0] = 1;
			buf->m[1][1] = 0;
			buf->m[1][2] = 0;
			break;
		case DRM_ROTATION_270:
			buf->src_width = fb->height;
			buf->src_height = fb->width;

			buf->m[0][0] = 0;
			buf->m[0][1] = 1;
			buf->m[0][2] = 0;

			buf->m[1][0] = -1;
			buf->m[1][1] = 0;
			buf->m[1][2] = buf->src_height - 1;
			break;
		case DRM_ROTATION_180:
			buf->src_width = fb->width;
			buf->src_height = fb->height;

			buf->m[0][0] = -1;
			buf->m[0][1] = 0;
			buf->m[0][2] = buf->src_width - 1;

			buf->m[1][0] = 0;
			buf->m[1][1] = -1;
			buf->m[1][2] = buf->src_height - 1;
			break;
		case DRM_ROTATION_0:
		default:
			buf->src_width = fb->width;
			buf->src_height = fb->height;

			buf->m[0][0] = 1;
			buf->m[0][1] = 0;
			buf->m[0][2] = 0;

			buf->m[1][0] = 0;
			buf->m[1][1] = 1;
			buf->m[1][2] = 0;
			break;
	}

	fb->count_bufs ++;

	LOG(INFO, "Created FB buf: %dx%d(%dx%d) for rotate=%d",
	    buf->width, buf->height, buf->src_width, buf->src_height,
	    buf->rotation * 90);

	if (fb_buf_lock(fb, buf)) {
		memset(buf->lock.map, 0, buf->size);
		fb_buf_unlock(fb, buf);
	}
	return 0;

destroy_buffer:
	destroy_dumb.handle = create_dumb.handle;

	drmIoctl(fb->drm->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy_dumb);

	return ret;
}

void fb_buffer_destroy(fb_t* fb)
{
	struct drm_mode_destroy_dumb destroy_dumb;

	fb_for_each_buf(fb, buf) {
		if (buf->lock.count) {
			munmap(buf->lock.map, buf->size);
			buf->lock.map = NULL;
			buf->lock.count = 0;
		}

		LOG(INFO, "Destroying FB buf: %dx%d for rotate=%d",
		    buf->width, buf->height, buf->rotation * 90);

		drmModeRmFB(fb->drm->fd, buf->fb_id);
		buf->fb_id = 0;

		destroy_dumb.handle = buf->handle;
		drmIoctl(fb->drm->fd, DRM_IOCTL_MODE_DESTROY_DUMB,
			 &destroy_dumb);
		buf->handle = 0;
	}

	fb->count_bufs = 0;
}

int fb_buffer_init(fb_t* fb)
{
	const char *buf;
	int r;

	fb->drm = drm_get();
	if (!fb->drm)
		return -ENODEV;

	fb->width = fb->height = INT32_MAX;
	drm_for_each_output(fb->drm, output) {
		fb->width = MIN(fb->width, drm_output_width(output));
		fb->height = MIN(fb->height, drm_output_height(output));
	}

	LOG(INFO, "Initing FB: %dx%d", fb->width, fb->height);

	drm_for_each_output(fb->drm, output) {
		r = fb_buffer_ensure(fb, output);
		if (r < 0) {
			LOG(ERROR, "failed to create buffer for %s",
			    output->name);
			return r;
		}
	}

	buf = getenv("FRECON_FB_SCALE");
	if (buf) {
		fb->scaling = atoi(buf);
		if (fb->scaling < 1)
			fb->scaling = 1;
	}

	return 0;
}

fb_t* fb_init(void)
{
	fb_t* fb;

	fb = (fb_t*)calloc(1, sizeof(fb_t));
	if (!fb)
		return NULL;

	fb_buffer_init(fb);

	return fb;
}

void fb_close(fb_t* fb)
{
	if (!fb)
		return;

	fb_buffer_destroy(fb);

	free(fb);
}

int32_t fb_setmode(fb_t* fb)
{
	if (!fb->drm)
		return 0;

	drm_for_each_output(fb->drm, output) {
		fb_for_each_buf(fb, buf) {
			if (buf->rotation == output->rotation) {
				int32_t r = drm_setmode(fb->drm, output,
							buf->fb_id,
							buf->src_width,
							buf->src_height);
				if (r < 0)
					LOG(ERROR, "Failed to set mode for %s",
					    output->name);
				break;
			}
		}
	}

	return 0;
}

bool fb_lock(fb_t* fb) {
	fb_for_each_buf(fb, buf) {
		if (fb_buf_lock(fb, buf))
			continue;

		fb_for_each_buf(fb, tmp) {
			if (tmp == buf)
				break;
			fb_buf_unlock(fb, tmp);
		}
		return false;
	}
	return true;
}

void fb_unlock(fb_t* fb) {
	fb_for_each_buf(fb, buf)
		fb_buf_unlock(fb, buf);
}

int32_t fb_getwidth(fb_t* fb)
{
	return fb->width;
}

int32_t fb_getheight(fb_t* fb)
{
	return fb->height;
}

int32_t fb_getscaling(fb_t* fb)
{
	return fb->scaling;
}

bool fb_stepper_init(fb_stepper_t *s, fb_t *fb, int32_t x, int32_t y, uint32_t width, uint32_t height)
{
	s->fb = fb;
	s->start_x = x;
	s->start_y = y;
	s->w = width;
	s->h = height;
	s->x = 0;
	s->y = 0;

	/* quick check if whole rect is outside fb */
	if (x + width <= 0 || y + height <= 0)
		return false;

	s->max_x = s->fb->width;
	s->max_y = s->fb->height;
	if (x >= s->max_x || y >= s->max_y)
		return false;

	return true;
}

bool fb_stepper_step_x(fb_stepper_t *s, uint32_t rgba)
{
	int32_t x = s->start_x + s->x;
	int32_t y = s->start_y + s->y;
	int32_t p;

	if (x >= 0 && x < s->max_x && y >= 0 && y < s->max_y) {
		fb_for_each_buf(s->fb, buf) {
			p = (x * buf->m[0][0] + y * buf->m[0][1] + buf->m[0][2])
				+ (x * buf->m[1][0] + y * buf->m[1][1] +
				   buf->m[1][2]) * buf->pitch / 4;
			buf->lock.map[p] = rgba;
		}
	}

	s->x++;
	if (s->x >= s->w) {
		s->x = 0;
		return false;
	}
	return true;
}

bool fb_stepper_step_y(fb_stepper_t *s)
{
	s->y++;
	return s->y < s->h;
}
