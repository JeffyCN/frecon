/*
 * Copyright 2014 The ChromiumOS Authors
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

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

#include "drm.h"
#include "util.h"

static drm_t* g_drm = NULL;
drm_t *drm_get()
{
	return g_drm;
}

/* Get current CRTC for given connector_id. */
static bool get_crtc_for_connector(drm_t* drm, uint32_t connector_id, uint32_t* ret_crtc_id)
{
	drmModeConnector* connector = drmModeGetConnector(drm->fd, connector_id);
	drmModeEncoder* encoder;
	uint32_t crtc_id = 0;

	if (!connector)
		return false; /* Error. */

	if (!connector->encoder_id) {
		drmModeFreeConnector(connector);
		goto out; /* Not connected. */
	}

	encoder = drmModeGetEncoder(drm->fd, connector->encoder_id);
	if (!encoder) {
		drmModeFreeConnector(connector);
		goto out; /* Error. */
	}

	crtc_id = encoder->crtc_id;

	drmModeFreeEncoder(encoder);
	drmModeFreeConnector(connector);
out:
	if (ret_crtc_id)
		*ret_crtc_id = crtc_id;

	return !!crtc_id; /* Connected. */
}

/* Find CRTC for given connector_id. */
static bool find_crtc_for_connector(drm_t* drm, uint32_t connector_id, uint32_t* ret_crtc_id)
{
	int enc;
	int32_t crtc_id = -1;
	drmModeConnector* connector = drmModeGetConnector(drm->fd, connector_id);

	if (!connector)
		return false;

	for (enc = 0; enc < connector->count_encoders; enc++) {
		int crtc;
		drmModeEncoder* encoder = drmModeGetEncoder(drm->fd, connector->encoders[enc]);

		if (encoder) {
			for (crtc = 0; crtc < drm->resources->count_crtcs; crtc++) {
				if (!(encoder->possible_crtcs & (1 << crtc)))
					continue;

				crtc_id = drm->resources->crtcs[crtc];
			}

			drmModeFreeEncoder(encoder);
			if (crtc_id != -1) {
				if (ret_crtc_id)
					*ret_crtc_id = crtc_id;
				drmModeFreeConnector(connector);
				return true;
			}
		}
	}

	drmModeFreeConnector(connector);
	return false;
}

static int drm_is_primary_plane(drm_t* drm, uint32_t plane_id)
{
	uint32_t p;
	bool found = false;
	int ret = -1;

	drmModeObjectPropertiesPtr props;
	props = drmModeObjectGetProperties(drm->fd,
					   plane_id,
					   DRM_MODE_OBJECT_PLANE);
	if (!props) {
		LOG(ERROR, "Unable to get plane properties: %m");
		return -1;
	}

	for (p = 0; p < props->count_props && !found; p++) {
		drmModePropertyPtr prop;
		prop = drmModeGetProperty(drm->fd, props->props[p]);
		if (prop) {
			if (strcmp("type", prop->name) == 0) {
				found = true;
				ret = (props->prop_values[p] == DRM_PLANE_TYPE_PRIMARY);
			}
			drmModeFreeProperty(prop);
		}
	}

	drmModeFreeObjectProperties(props);

	return ret;
}

static bool drm_is_internal(unsigned type)
{
	unsigned t;
	unsigned kInternalConnectors[] = {
		DRM_MODE_CONNECTOR_LVDS,
		DRM_MODE_CONNECTOR_eDP,
		DRM_MODE_CONNECTOR_DSI,
	};
	for (t = 0; t < ARRAY_SIZE(kInternalConnectors); t++)
		if (type == kInternalConnectors[t])
			return true;
	return false;
}

static drmModeConnector* find_first_connected_connector(drm_t* drm, bool internal, bool external)
{
	for (int i = 0; i < drm->resources->count_connectors; i++) {
		drmModeConnector* connector;

		connector = drmModeGetConnector(drm->fd, drm->resources->connectors[i]);
		if (connector) {
			bool is_internal = drm_is_internal(connector->connector_type);
			if (!internal && is_internal)
				continue;
			if (!external && !is_internal)
				continue;
			if ((connector->count_modes > 0) &&
					(connector->connection == DRM_MODE_CONNECTED))
				return connector;

			drmModeFreeConnector(connector);
		}
	}
	return NULL;
}

static uint32_t find_main_monitor(drm_t* drm)
{
	drmModeConnector* connector;
	uint32_t connector_id = 0;

	/*
	 * Find the LVDS/eDP/DSI connectors. Those are the main screens.
	 */
	connector = find_first_connected_connector(drm, true, false);

	/*
	 * Now try external connectors.
	 */
	if (!connector)
		connector = find_first_connected_connector(drm, false, true);

	/*
	 * If we still didn't find a connector, give up and return.
	 */
	if (!connector)
		return 0;

	if (connector->count_modes)
		connector_id = connector->connector_id;

	drmModeFreeConnector(connector);
	return connector_id;
}

static bool drm_is_connected(drm_t* drm, uint32_t connector_id)
{
	drmModeConnector* connector = drmModeGetConnector(drm->fd, connector_id);
	if (!connector)
		return false;

	if (connector->connection == DRM_MODE_CONNECTED) {
		drmModeFreeConnector(connector);
		return true;
	}
	drmModeFreeConnector(connector);
	return false;
}

/* based on weston-13: libweston/backend-drm/drm.c */
static const char *const connector_type_names[] = {
	[DRM_MODE_CONNECTOR_Unknown]     = "Unknown",
	[DRM_MODE_CONNECTOR_VGA]         = "VGA",
	[DRM_MODE_CONNECTOR_DVII]        = "DVI-I",
	[DRM_MODE_CONNECTOR_DVID]        = "DVI-D",
	[DRM_MODE_CONNECTOR_DVIA]        = "DVI-A",
	[DRM_MODE_CONNECTOR_Composite]   = "Composite",
	[DRM_MODE_CONNECTOR_SVIDEO]      = "SVIDEO",
	[DRM_MODE_CONNECTOR_LVDS]        = "LVDS",
	[DRM_MODE_CONNECTOR_Component]   = "Component",
	[DRM_MODE_CONNECTOR_9PinDIN]     = "DIN",
	[DRM_MODE_CONNECTOR_DisplayPort] = "DP",
	[DRM_MODE_CONNECTOR_HDMIA]       = "HDMI-A",
	[DRM_MODE_CONNECTOR_HDMIB]       = "HDMI-B",
	[DRM_MODE_CONNECTOR_TV]          = "TV",
	[DRM_MODE_CONNECTOR_eDP]         = "eDP",
	[DRM_MODE_CONNECTOR_VIRTUAL]     = "Virtual",
	[DRM_MODE_CONNECTOR_DSI]         = "DSI",
	[DRM_MODE_CONNECTOR_DPI]         = "DPI",
};

static char *drm_make_name(drm_t *drm, uint32_t connector_id)
{
	drmModeConnector *connector;
	char *name;
	const char *type_name = NULL;
	int ret;

	connector = drmModeGetConnector(drm->fd, connector_id);
	if (!connector)
		return NULL;

	if (connector->connector_type < ARRAY_SIZE(connector_type_names))
		type_name = connector_type_names[connector->connector_type];

	if (!type_name)
		type_name = "UNNAMED";

	ret = asprintf(&name, "%s-%d", type_name, connector->connector_type_id);
	if (ret < 0)
		name = NULL;

	drmModeFreeConnector(connector);
	return name;
}

static bool drm_get_mode(drm_t* drm, drm_output_t *output)
{
	drmModeConnector *connector;
	drmModeModeInfo *preferred = NULL, *mode;
	int i;

	connector = drmModeGetConnector(drm->fd, output->connector_id);
	if (!connector)
		return false;

	if (connector->connection != DRM_MODE_CONNECTED ||
	    !connector->count_modes)
		goto err;

	for (i = 0; i < connector->count_modes; i++) {
		mode = &connector->modes[i];

		if (!preferred && mode->type & DRM_MODE_TYPE_PREFERRED)
			preferred = mode;

		if (mode->hdisplay == output->preferred_width &&
		    mode->vdisplay == output->preferred_height) {
			preferred = mode;
			break;
		}
	}

	if (preferred)
		output->mode = *preferred;
	else
		output->mode = connector->modes[connector->count_modes - 1];

	drmModeFreeConnector(connector);
	return true;
err:
	drmModeFreeConnector(connector);
	return false;
}

static bool drm_remove_output(drm_t* drm, uint32_t connector_id)
{
	if (!connector_id)
		return false;

	drm_for_each_output(drm, output) {
		if (output->connector_id != connector_id)
			continue;

		LOG(INFO, "Removing output(%s)", output->name);

		drmModeSetCrtc(drm->fd, output->crtc_id, -1, 0, 0,
			       NULL, -1, NULL);

		free(output->name);

		/* Hacky way to remove entry */
		do {
			memcpy(output, output + 1, sizeof(*output));
			output ++;
		} while (output->connector_id);

		drm->count_outputs --;
		return true;
	}

	return false;
}

static bool drm_add_output(drm_t* drm, uint32_t connector_id)
{
	drmModePlaneResPtr pres;
	drm_output_t *output;
	uint32_t crtc_pipe = 0, count_primaries = 0;
	const char *env;
	int i;

	if (!connector_id)
		return false;

	drm_remove_output(drm, connector_id);

	if (drm->count_outputs >= MAX_OUTPUTS)
		return false;

	if (!drm_is_connected(drm, connector_id))
		return false;

	output = &drm->outputs[drm->count_outputs];
	output->connector_id = connector_id;

	output->name = drm_make_name(drm, connector_id);
	if (!output->name)
		goto err;

	if (!drm_get_mode(drm, output))
		goto err;

	if (!get_crtc_for_connector(drm, connector_id, &output->crtc_id) &&
	    !find_crtc_for_connector(drm, connector_id, &output->crtc_id))
		goto err;

	for (i = 0; i < drm->resources->count_crtcs; i++) {
		if (drm->resources->crtcs[i] == output->crtc_id) {
			crtc_pipe = i;
			break;
		}
	}

	pres = drmModeGetPlaneResources(drm->fd);
	if (!pres)
		goto err;

	for (i = 0; i < (int)pres->count_planes; i++) {
		drmModePlanePtr plane;

		if (!drm_is_primary_plane(drm, pres->planes[i]))
			continue;

		count_primaries ++;

		if ((count_primaries - 1) != crtc_pipe)
			continue;

		plane = drmModeGetPlane(drm->fd, pres->planes[i]);
		if (plane) {
			if (plane->possible_crtcs & 1 << crtc_pipe)
				output->plane_id = plane->plane_id;
			drmModeFreePlane(plane);
		}
		break;
	}

	drmModeFreePlaneResources(pres);

	if (!output->plane_id)
		goto err;

	/* For example: FRECON_OUTPUT_CONFIG="fit:0,DSI-1=stretch:90:1920x1080" */
	if ((env = getenv("FRECON_OUTPUT_CONFIG"))) {
		char fill[64] = "\0";
		int rotation = 0;

		if (strstr(env, output->name))
			env = strstr(env, output->name) +
				strlen(output->name) + 1;

		output->preferred_width = output->preferred_height = 0;
		sscanf(env, "%[a-z]", fill);
		sscanf(env, "%*[^0-9,]%d", &rotation);
		sscanf(env, "%*[^0-9,]%*d:%dx%d",
		       &output->preferred_width, &output->preferred_height);

		if (!strcmp(fill, "fit"))
			output->fill = DRM_FILL_FIT;
		else if (!strcmp(fill, "stretch"))
			output->fill = DRM_FILL_STRETCH;
		else if (!strcmp(fill, "none"))
			output->fill = DRM_FILL_NONE;

		if (rotation == 90)
			output->rotation = DRM_ROTATION_90;
		else if (rotation == 180)
			output->rotation = DRM_ROTATION_180;
		else if (rotation == 270)
			output->rotation = DRM_ROTATION_270;
		else
			output->rotation = DRM_ROTATION_0;
	} else if ((env = getenv("FRECON_FB_ROTATE"))) {
		int rotation = atoi(env);

		if (rotation == 90)
			output->rotation = DRM_ROTATION_90;
		else if (rotation == 180)
			output->rotation = DRM_ROTATION_180;
		else if (rotation == 270)
			output->rotation = DRM_ROTATION_270;
		else
			output->rotation = DRM_ROTATION_0;
	}

	drm->count_outputs ++;

	LOG(INFO, "Added output(%s): fill=%s, rotate=%d, %dx%d", output->name,
	    (output->fill == DRM_FILL_FIT) ? "fit" :
	    (output->fill == DRM_FILL_STRETCH ? "stretch" : "none"),
	    output->rotation * 90,
	    output->preferred_width, output->preferred_height);

	return true;
err:
	if (output->name)
		free(output->name);

	memset(output, 0, sizeof(*output));
	return false;
}

static void drm_fini(drm_t* drm)
{
	drm_output_t *output;

	if (!drm)
		return;

	if (drm->fd < 0) {
		free(drm);
		return;
	}

	output = &drm->outputs[0];
	while (output->connector_id)
		drm_remove_output(drm, output->connector_id);

	if (drm->resources)
		drmModeFreeResources(drm->resources);

	drmClose(drm->fd);

	free(drm);
}

void drm_close(void)
{
	if (!g_drm)
		return;

	drm_fini(g_drm);
	g_drm = NULL;
}

/*
 * Find DRM object to display frecon on.
 */
static drm_t* drm_scan(void)
{
	int ret;
	uint64_t atomic = 0;
	drmVersionPtr version;
	drm_t* drm = calloc(1, sizeof(drm_t));

	if (!drm)
		return NULL;

	drm->fd = drmOpen("rockchip", NULL);
	if (drm->fd < 0) {
		drm->fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC, 0);
		if (drm->fd < 0) {
			drm_fini(drm);
			return NULL;
		}
	}

	/* Set universal planes cap if possible. Ignore any errors. */
	drmSetClientCap(drm->fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);

	ret = drmGetCap(drm->fd, DRM_CLIENT_CAP_ATOMIC, &atomic);
	if (!ret && atomic) {
		ret = drmSetClientCap(drm->fd, DRM_CLIENT_CAP_ATOMIC, 1);
		if (ret < 0)
			LOG(ERROR, "Failed to set atomic cap.");
	}

	drm->resources = drmModeGetResources(drm->fd);
	if (!drm->resources) {
		drm_fini(drm);
		return NULL;
	}

	/* Expect at least one crtc so we do not try to run on VGEM. */
	if (drm->resources->count_crtcs == 0 || drm->resources->count_connectors == 0) {
		drm_fini(drm);
		return NULL;
	}

	version = drmGetVersion(drm->fd);
	if (version) {
		LOG(INFO,
		    "Frecon using drm driver %s, version %d.%d, date(%s), desc(%s)",
		    version->name,
		    version->version_major,
		    version->version_minor,
		    version->date,
		    version->desc);
		drmFreeVersion(version);
	}

	return drm;
}

bool drm_init(void)
{
	drm_t *drm;
	uint32_t connector_id;
	const char *env;
	int i;

	drm_close();

	drm = drm_scan();
	if (!drm)
		return false;

	env = getenv("FRECON_SINGLE_HEAD");
	if (env && !strcmp(env, "1")) {
		LOG(INFO, "Single head mode.");
		drm->single_head = true;
	}

	if (drm->single_head) {
		connector_id = find_main_monitor(drm);
		drm_add_output(drm, connector_id);
	} else {
		for (i = 0; i < drm->resources->count_connectors; i++) {
			connector_id = drm->resources->connectors[i];
			drm_add_output(drm, connector_id);
		}
	}

	LOG(INFO, "Inited with %d outputs", drm->count_outputs);

	g_drm = drm;
	return true;
}

/* Return true if we already has it and will keep it */
static bool drm_got_output(drm_t *drm, uint32_t connector_id)
{
	drm_for_each_output(drm, output) {
		drmModeModeInfo mode = output->mode;

		if (output->connector_id != connector_id)
			continue;

		/* Check connected and the preferred mode is unchanged */
		if (drm_is_connected(drm, connector_id)) {
		    if (drm_get_mode(drm, output) &&
			!strcmp(mode.name, output->mode.name))
			    return true;
		}

		output->mode = mode;
		break;
	}

	return false;
}

/*
 * Returns true if connector/crtc/driver have changed and framebuffer object have to be re-created.
 */
bool drm_rescan(void)
{
	drm_t* drm = g_drm;
	uint32_t connector_id;
	bool changed;
	int i;

	drmModeFreeResources(drm->resources);

	drm->resources = drmModeGetResources(drm->fd);
	if (!drm->resources)
		goto err;

	if (drm->single_head) {
		connector_id = find_main_monitor(drm);
		if (drm_got_output(drm, connector_id))
			goto out;

		if (drm_remove_output(drm, drm->outputs[0].connector_id))
			changed = true;

		if (drm_add_output(drm, connector_id))
			changed = true;

		goto out;
	}

	for (i = 0; i < drm->resources->count_connectors; i++) {
		connector_id = drm->resources->connectors[i];

		if (!drm_is_connected(drm, connector_id)) {
			if (drm_remove_output(drm, connector_id))
				changed = true;
			continue;
		}

		if (drm_got_output(drm, connector_id))
			continue;

		drm_add_output(drm, connector_id);
		changed = true;
	}
out:
	if (changed)
		LOG(INFO, "Updated with %d outputs", drm->count_outputs);

	return changed;
err:
	drm_fini(drm);
	g_drm = NULL;
	return true;
}

int32_t drm_setmode(drm_t *drm, drm_output_t *output, uint32_t fb_id,
		    uint32_t src_w, uint32_t src_h)
{
	uint32_t dst_x, dst_y, dst_w, dst_h;
	int32_t ret;

	if (!output)
		return 0;

	/* Make sure that all planes and cursor are disabled on the CRTC */
	drmModeSetCrtc(drm->fd, output->crtc_id, 0, 0, 0, NULL, 0, NULL);

	if (!fb_id)
		return 0;

	LOG(INFO, "Displaying on output(%s)", output->name);

	ret = drmModeSetCrtc(drm->fd, output->crtc_id, fb_id, 0, 0,
			     &output->connector_id, 1, &output->mode);
	if (ret) {
		LOG(ERROR, "Unable to set crtc:%d connector:%d %m",
		    output->crtc_id, output->connector_id);
		return ret;
	}

	dst_x = dst_y = 0;
	dst_w = output->mode.hdisplay;
	dst_h = output->mode.vdisplay;

	switch(output->fill) {
	case DRM_FILL_NONE:
		dst_w = src_w;
		dst_h = src_h;
		break;
	case DRM_FILL_FIT:
		if (dst_w * src_h > src_w * dst_h)
			dst_w = src_w * dst_h / src_h;
		else
			dst_h = dst_w * src_h / src_w;
		break;
	case DRM_FILL_STRETCH:
	default:
		break;
	}

	return drmModeSetPlane(drm->fd, output->plane_id, output->crtc_id,
                         fb_id, 0, dst_x, dst_y, dst_w, dst_h,
                         0, 0, src_w << 16, src_h << 16);
}
