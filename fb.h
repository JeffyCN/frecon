/*
 * Copyright 2014 The ChromiumOS Authors
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef FB_H
#define FB_H

#include "drm.h"

typedef struct {
	int32_t count;
	uint64_t map_offset;
	uint32_t* map;
} fb_lock_t;

typedef struct {
	uint32_t handle;

	uint32_t width;
	uint32_t height;
	uint32_t pitch;
	uint32_t size;

	uint32_t src_width;
	uint32_t src_height;

	uint32_t fb_id;

	int32_t m[2][3];

	drm_rotation_t rotation;
	fb_lock_t lock;
} fb_buf_t;

typedef struct {
	drm_t *drm;

	int32_t width;
	int32_t height;

	int32_t scaling;

	fb_buf_t bufs[DRM_ROTATION_MAX];
	uint32_t count_bufs;
} fb_t;

typedef struct {
	fb_t *fb;
	int32_t start_x, start_y;
	int32_t x, y, w, h;
	int32_t max_x, max_y;
} fb_stepper_t;

#define fb_for_each_buf(fb, buf) \
	for (fb_buf_t *buf = &(fb)->bufs[0]; buf->handle; buf++)

fb_t* fb_init(void);
void fb_close(fb_t* fb);
int32_t fb_setmode(fb_t* fb);
int fb_buffer_init(fb_t* fb);
void fb_buffer_destroy(fb_t* fb);
bool fb_lock(fb_t* fb);
void fb_unlock(fb_t* fb);
int32_t fb_getwidth(fb_t* fb);
int32_t fb_getheight(fb_t* fb);
int32_t fb_getscaling(fb_t* fb);
bool fb_stepper_init(fb_stepper_t *s, fb_t *fb, int32_t x, int32_t y, uint32_t width, uint32_t height);
bool fb_stepper_step_x(fb_stepper_t *s, uint32_t rgba);
bool fb_stepper_step_y(fb_stepper_t *s);

#endif
