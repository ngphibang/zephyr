/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/__assert.h>
#include <zephyr/sys/util.h>

#include <zephyr/mpipe/mpipe_pad.h>
#include <zephyr/mpipe/erpc/mpipe_erpc.h>
#include <zephyr/mpipe/erpc/mpipe_erpc_aud.h>

#include "mpipe_stream_common.h"
#include "mpipe_erpc_aud_objects.h"

/* The direction crosses the wire as its numeric value */
BUILD_ASSERT((int)MPIPE_RPC_PAD_UNKNOWN == (int)MPIPE_PAD_UNKNOWN);
BUILD_ASSERT((int)MPIPE_RPC_PAD_SRC == (int)MPIPE_PAD_SRC);
BUILD_ASSERT((int)MPIPE_RPC_PAD_SINK == (int)MPIPE_PAD_SINK);

/* mpipe_aud_format.erpc returns -5 for -EIO when a call fails in eRPC */
BUILD_ASSERT(EIO == 5);

static void mpipe_erpc_aud_caps_to_rpc(const struct audio_caps *caps, mpipe_rpc_aud_caps *rpc)
{
	rpc->min_total_channels = caps->min_total_channels;
	rpc->max_total_channels = caps->max_total_channels;
	rpc->supported_sample_rates = caps->supported_sample_rates;
	rpc->supported_bit_widths = caps->supported_bit_widths;
	rpc->min_num_buffers = caps->min_num_buffers;
	rpc->min_frame_interval = caps->min_frame_interval;
	rpc->max_frame_interval = caps->max_frame_interval;
	rpc->interleaved = caps->interleaved;
	rpc->format = caps->format;
}

static void mpipe_erpc_aud_rpc_to_caps(const mpipe_rpc_aud_caps *rpc, struct audio_caps *caps)
{
	caps->min_total_channels = rpc->min_total_channels;
	caps->max_total_channels = rpc->max_total_channels;
	caps->supported_sample_rates = rpc->supported_sample_rates;
	caps->supported_bit_widths = rpc->supported_bit_widths;
	caps->min_num_buffers = rpc->min_num_buffers;
	caps->min_frame_interval = rpc->min_frame_interval;
	caps->max_frame_interval = rpc->max_frame_interval;
	caps->interleaved = rpc->interleaved;
	caps->format = rpc->format;
}

static int mpipe_erpc_aud_get_buf_caps(struct mpipe_rpc_channel *channel,
				       enum mpipe_pad_direction direction, uint8_t *min_buffers,
				       uint16_t *buf_align)
{
	uint32_t instance;
	erpc_client_t client = mpipe_erpc_channel_lock(channel, &instance);
	int32_t ret;

	ret = mpipe_erpc_aud_objects_get_buf_caps(client, instance, (uint8_t)direction, min_buffers,
						  buf_align);
	mpipe_erpc_channel_unlock(channel);

	return ret;
}

static int mpipe_erpc_aud_get_format_caps(struct mpipe_rpc_channel *channel,
					  enum mpipe_pad_direction direction, uint8_t ind,
					  struct audio_caps *caps)
{
	mpipe_rpc_aud_caps rpc;
	uint32_t instance;
	erpc_client_t client = mpipe_erpc_channel_lock(channel, &instance);
	int32_t ret;

	ret = mpipe_erpc_aud_objects_get_format_caps(client, instance, (uint8_t)direction, ind,
						     &rpc);
	mpipe_erpc_channel_unlock(channel);
	if (ret != 0) {
		return ret;
	}

	mpipe_erpc_aud_rpc_to_caps(&rpc, caps);

	return 0;
}

static int mpipe_erpc_aud_set_format(struct mpipe_rpc_channel *channel,
				     struct mpipe_aud_format *fmt)
{
	mpipe_rpc_aud_format rpc = {
		.type = (uint8_t)fmt->direction,
		.format = fmt->format,
		.sample_rate = fmt->sample_rate,
		.bit_width = fmt->bit_width,
		.channels = fmt->channels,
		.frame_interval = fmt->frame_interval,
		.interleaved = fmt->interleaved,
		.size = fmt->size,
	};
	uint32_t instance;
	erpc_client_t client;
	int32_t ret;

	client = mpipe_erpc_channel_lock(channel, &instance);
	ret = mpipe_erpc_aud_objects_set(client, instance, &rpc);
	mpipe_erpc_channel_unlock(channel);
	if (ret != 0) {
		return ret;
	}

	/* The server fills in what the format implies: the size of a buffer */
	fmt->size = rpc.size;

	return 0;
}

static int mpipe_erpc_aud_transform_cap(struct mpipe_rpc_channel *channel,
					enum mpipe_pad_direction direction, uint16_t ind,
					const struct audio_caps *caps,
					struct audio_caps *other_caps)
{
	mpipe_rpc_aud_caps rpc;
	mpipe_rpc_aud_caps other_rpc;
	uint32_t instance;
	erpc_client_t client;
	int32_t ret;

	mpipe_erpc_aud_caps_to_rpc(caps, &rpc);

	client = mpipe_erpc_channel_lock(channel, &instance);
	ret = mpipe_erpc_aud_objects_transform_cap(client, instance, (uint8_t)direction, ind,
						   &rpc, &other_rpc);
	mpipe_erpc_channel_unlock(channel);
	if (ret != 0) {
		return ret;
	}

	mpipe_erpc_aud_rpc_to_caps(&other_rpc, other_caps);

	return 0;
}

static int mpipe_erpc_aud_set_property(struct mpipe_rpc_channel *channel, uint32_t key,
				       int32_t value)
{
	uint32_t instance;
	erpc_client_t client = mpipe_erpc_channel_lock(channel, &instance);
	int32_t ret;

	ret = mpipe_erpc_aud_objects_set_property(client, instance, key, value);
	mpipe_erpc_channel_unlock(channel);

	return ret;
}

static int mpipe_erpc_aud_get_property(struct mpipe_rpc_channel *channel, uint32_t key,
				       int32_t *value)
{
	uint32_t instance;
	erpc_client_t client = mpipe_erpc_channel_lock(channel, &instance);
	int32_t ret;

	ret = mpipe_erpc_aud_objects_get_property(client, instance, key, value);
	mpipe_erpc_channel_unlock(channel);

	return ret;
}

static const struct mpipe_aud_rpc_ops mpipe_erpc_aud_ops = {
	.get_buf_caps = mpipe_erpc_aud_get_buf_caps,
	.get_format_caps = mpipe_erpc_aud_get_format_caps,
	.set_format = mpipe_erpc_aud_set_format,
	.transform_cap = mpipe_erpc_aud_transform_cap,
	.set_property = mpipe_erpc_aud_set_property,
	.get_property = mpipe_erpc_aud_get_property,
};

int mpipe_erpc_aud_channel_get(const struct device *ipc, const char *ept_name, uint32_t function,
			       struct mpipe_aud_rpc_channel *aud_channel)
{
	__ASSERT_NO_MSG(aud_channel != NULL);

	aud_channel->channel = mpipe_erpc_channel_get(ipc, ept_name, function);
	if (aud_channel->channel == NULL) {
		return -ENOMEM;
	}

	aud_channel->ops = &mpipe_erpc_aud_ops;

	return 0;
}
