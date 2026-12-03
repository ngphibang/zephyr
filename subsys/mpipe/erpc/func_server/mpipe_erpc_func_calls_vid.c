/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * This file builds for a core that does not run Zephyr: it takes the headers
 * of the C library, of the function server and those erpcgen generates.
 */

#include <zephyr/mpipe/erpc/mpipe_func_server.h>

#include "mpipe_erpc_func_calls.h"

static void cap_to_rpc(const struct mpipe_func_vid_cap *cap, mpipe_rpc_video_format_cap *rpc)
{
	rpc->pixelformat = cap->pixelformat;
	rpc->width_min = cap->width_min;
	rpc->width_max = cap->width_max;
	rpc->height_min = cap->height_min;
	rpc->height_max = cap->height_max;
	rpc->width_step = cap->width_step;
	rpc->height_step = cap->height_step;
}

int32_t mpipe_erpc_func_calls_vid_get_buf_caps(void *ctx, uint32_t instance, uint8_t direction,
					       uint8_t *min_buffers, uint16_t *buf_align)
{
	return mpipe_func_server_vid_get_buf_caps(ctx, instance, direction, min_buffers, buf_align);
}

int32_t mpipe_erpc_func_calls_vid_get_caps(void *ctx, uint32_t instance, uint8_t direction,
					   uint8_t ind, mpipe_rpc_video_format_cap *vfc)
{
	struct mpipe_func_vid_cap cap;
	int ret;

	ret = mpipe_func_server_vid_get_caps(ctx, instance, direction, ind, &cap);
	if (ret != 0) {
		return ret;
	}

	cap_to_rpc(&cap, vfc);

	return 0;
}

int32_t mpipe_erpc_func_calls_vid_set(void *ctx, uint32_t instance, mpipe_rpc_video_format *fmt)
{
	struct mpipe_func_vid_format vid = {
		.type = fmt->type,
		.pixelformat = fmt->pixelformat,
		.width = fmt->width,
		.height = fmt->height,
	};
	int ret;

	ret = mpipe_func_server_vid_set_format(ctx, instance, &vid);
	if (ret != 0) {
		return ret;
	}

	fmt->pitch = vid.pitch;
	fmt->size = vid.size;

	return 0;
}

int32_t mpipe_erpc_func_calls_vid_transform_cap(void *ctx, uint32_t instance, uint8_t direction,
						uint16_t ind, const mpipe_rpc_video_format_cap *vfc,
						mpipe_rpc_video_format_cap *other_vfc)
{
	/* What the wire does not carry of a capability is left for the function server to fill */
	struct mpipe_func_vid_cap cap = {
		.pixelformat = vfc->pixelformat,
		.width_min = vfc->width_min,
		.width_max = vfc->width_max,
		.height_min = vfc->height_min,
		.height_max = vfc->height_max,
		.width_step = vfc->width_step,
		.height_step = vfc->height_step,
	};
	struct mpipe_func_vid_cap other;
	int ret;

	ret = mpipe_func_server_vid_transform_cap(ctx, instance, direction, ind, &cap, &other);
	if (ret != 0) {
		return ret;
	}

	cap_to_rpc(&other, other_vfc);

	return 0;
}
