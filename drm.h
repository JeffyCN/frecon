/*
 * Copyright 2014 The ChromiumOS Authors
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef DRM_H
#define DRM_H

#include <stdbool.h>
#include <stdio.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#define MAX_OUTPUTS 16

typedef enum {
	DRM_FILL_NONE,
	DRM_FILL_FIT,
	DRM_FILL_STRETCH,
} drm_fill_t;

typedef enum {
	DRM_ROTATION_0,
	DRM_ROTATION_90,
	DRM_ROTATION_180,
	DRM_ROTATION_270,
	DRM_ROTATION_MAX,
} drm_rotation_t;

typedef struct _output_t {
	char *name;
	uint32_t connector_id;

	uint32_t crtc_id;
	uint32_t plane_id;
	drmModeModeInfo mode;

	drm_fill_t fill;
	drm_rotation_t rotation;

	uint32_t preferred_width;
	uint32_t preferred_height;
} drm_output_t;

typedef struct _drm_t {
	int fd;
	drmModeRes* resources;

	bool single_head;

	drm_output_t outputs[MAX_OUTPUTS];
	uint32_t count_outputs;
} drm_t;

#define drm_output_width(output) \
	(((output)->rotation == DRM_ROTATION_0 || \
	  (output)->rotation == DRM_ROTATION_180) ? \
	  (output)->mode.hdisplay : (output)->mode.vdisplay)

#define drm_output_height(output) \
	(((output)->rotation == DRM_ROTATION_0 || \
	  (output)->rotation == DRM_ROTATION_180) ? \
	  (output)->mode.vdisplay : (output)->mode.hdisplay)

#define drm_for_each_output(drm, output) \
	for (drm_output_t *output = &(drm)->outputs[0]; output->name; output++)

bool drm_init(void);
void drm_close(void);
drm_t* drm_get(void);
bool drm_rescan(void);
int32_t drm_setmode(drm_t *drm, drm_output_t *output, uint32_t fb_id,
		    uint32_t src_w, uint32_t src_h);

#endif
