/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * eRPC binding of the audio pipeline server: the MpipeAudFormat and
 * MpipeAudProperty calls of the audio transform clients of another core,
 * answered with the audio adapter of the pipeline server, next to the MpipeStream calls the generic
 * binding answers. Function n of the endpoint is pipeline n, and so is the
 * instance.
 */

#include <errno.h>

#include <zephyr/audio/audio_caps.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <zephyr/mpipe/erpc/mpipe_erpc.h>
#include <zephyr/mpipe/erpc/mpipe_erpc_aud.h>
#include <zephyr/mpipe/mpipe_object.h>
#include <zephyr/mpipe/mpipe_pad.h>
#include <zephyr/mpipe/aud/mpipe_aud_pipeline_server.h>

#include "mpipe_stream_common.h"
#include "mpipe_erpc_aud_server_objects.h"

LOG_MODULE_REGISTER(mpipe_erpc_aud_server, CONFIG_MPIPE_LOG_LEVEL);

/* The direction crosses the wire as its numeric value */
BUILD_ASSERT((int)MPIPE_RPC_PAD_UNKNOWN == (int)MPIPE_PAD_UNKNOWN);
BUILD_ASSERT((int)MPIPE_RPC_PAD_SRC == (int)MPIPE_PAD_SRC);
BUILD_ASSERT((int)MPIPE_RPC_PAD_SINK == (int)MPIPE_PAD_SINK);

static void caps_from_rpc(const mpipe_rpc_aud_caps *rpc, struct audio_caps *caps)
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

static void caps_to_rpc(const struct audio_caps *caps, mpipe_rpc_aud_caps *rpc)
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

static struct mpipe_pipeline_server *server_of(void *ctx, uint32_t instance)
{
	return mpipe_erpc_server_get_pipeline(ctx, instance);
}

static int32_t get_buf_caps(void *ctx, uint32_t instance, uint8_t direction, uint8_t *min_buffers,
			    uint16_t *buf_align)
{
	struct mpipe_pipeline_server *server = server_of(ctx, instance);

	if (server == NULL) {
		return -EBADF;
	}

	return mpipe_aud_pipeline_server_get_buf_caps(server, (enum mpipe_pad_direction)direction,
						      min_buffers, buf_align);
}

static int32_t get_format_caps(void *ctx, uint32_t instance, uint8_t direction, uint8_t ind,
			       mpipe_rpc_aud_caps *rpc)
{
	struct mpipe_pipeline_server *server = server_of(ctx, instance);
	struct audio_caps caps;
	int ret;

	if (server == NULL) {
		return -EBADF;
	}

	ret = mpipe_aud_pipeline_server_get_format_caps(server, (enum mpipe_pad_direction)direction,
							ind, &caps);
	if (ret != 0) {
		return ret;
	}

	caps_to_rpc(&caps, rpc);

	return 0;
}

static int32_t set_format(void *ctx, uint32_t instance, mpipe_rpc_aud_format *rpc)
{
	struct mpipe_pipeline_server *server = server_of(ctx, instance);
	struct mpipe_aud_format fmt = {
		.direction = (enum mpipe_pad_direction)rpc->type,
		.format = rpc->format,
		.sample_rate = rpc->sample_rate,
		.bit_width = rpc->bit_width,
		.channels = rpc->channels,
		.frame_interval = rpc->frame_interval,
		.interleaved = rpc->interleaved,
	};
	int ret;

	if (server == NULL) {
		return -EBADF;
	}

	ret = mpipe_aud_pipeline_server_set_format(server, &fmt);
	if (ret != 0) {
		LOG_WRN("Instance %u: format of the %s refused (%d)", instance,
			(rpc->type == (uint8_t)MPIPE_RPC_PAD_SINK) ? "input" : "output", ret);
		return ret;
	}

	rpc->size = fmt.size;

	return 0;
}

static int32_t transform_cap(void *ctx, uint32_t instance, uint8_t direction, uint16_t ind,
			     const mpipe_rpc_aud_caps *rpc, mpipe_rpc_aud_caps *other_rpc)
{
	struct mpipe_pipeline_server *server = server_of(ctx, instance);
	struct audio_caps caps;
	struct audio_caps other;
	int ret;

	if (server == NULL) {
		return -EBADF;
	}

	caps_from_rpc(rpc, &caps);

	ret = mpipe_aud_pipeline_server_transform_cap(server, (enum mpipe_pad_direction)direction,
						      ind, &caps, &other);
	if (ret != 0) {
		return ret;
	}

	caps_to_rpc(&other, other_rpc);

	return 0;
}

/* The properties the clients may set, given by the application */
static const struct mpipe_erpc_aud_prop *aud_props;
static size_t aud_num_props;

void mpipe_erpc_aud_server_set_props(const struct mpipe_erpc_aud_prop *props, size_t num_props)
{
	__ASSERT_NO_MSG(props != NULL || num_props == 0U);

	aud_props = props;
	aud_num_props = num_props;
}

static const struct mpipe_erpc_aud_prop *prop_of(uint32_t instance, uint32_t key)
{
	for (size_t i = 0U; i < aud_num_props; i++) {
		if (aud_props[i].instance == instance && aud_props[i].key == key) {
			return &aud_props[i];
		}
	}

	return NULL;
}

static int32_t set_property(void *ctx, uint32_t instance, uint32_t key, int32_t value)
{
	const struct mpipe_erpc_aud_prop *prop;

	if (server_of(ctx, instance) == NULL) {
		return -EBADF;
	}

	prop = prop_of(instance, key);
	if (prop == NULL) {
		return -ENOTSUP;
	}

	if (value < prop->min || value > prop->max) {
		return -EINVAL;
	}

	/* An integer property of an element is set by value */
	return mpipe_object_set_properties(prop->object, prop->prop, MPIPE_PROP_INT(value),
					   MPIPE_PROP_LIST_END);
}

static int32_t get_property(void *ctx, uint32_t instance, uint32_t key, int32_t *value)
{
	const struct mpipe_erpc_aud_prop *prop;
	int val = 0;
	int ret;

	if (server_of(ctx, instance) == NULL) {
		return -EBADF;
	}

	prop = prop_of(instance, key);
	if (prop == NULL) {
		return -ENOTSUP;
	}

	ret = mpipe_object_get_properties(prop->object, prop->prop, &val, MPIPE_PROP_LIST_END);
	if (ret == 0) {
		*value = (int32_t)val;
	}

	return ret;
}

int mpipe_erpc_aud_server_run(struct mpipe_pipeline_server *const *servers, uint32_t num_servers,
			      const struct device *ipc, const char *ept_name)
{
	static const struct mpipe_erpc_aud_objects_handler handler = {
		.get_buf_caps = get_buf_caps,
		.get_format_caps = get_format_caps,
		.set = set_format,
		.transform_cap = transform_cap,
		.set_property = set_property,
		.get_property = get_property,
	};
	struct mpipe_erpc_server *erpc_server;
	void *prop_service;
	void *service;

	__ASSERT_NO_MSG(servers != NULL && num_servers > 0U);
	__ASSERT_NO_MSG(ept_name != NULL);

	/* Returns once a client element has bound the endpoint */
	erpc_server = mpipe_erpc_server_create(servers, num_servers, ipc, ept_name);
	if (erpc_server == NULL) {
		return -EIO;
	}

	if (mpipe_erpc_aud_objects_service_create(&handler, erpc_server, &service,
						  &prop_service) != 0) {
		LOG_ERR("No audio service left for %s", ept_name);
		return -ENOMEM;
	}

	mpipe_erpc_server_add_service(erpc_server, service);
	mpipe_erpc_server_add_service(erpc_server, prop_service);

	LOG_INF("Serving %u audio pipelines on %s", num_servers, ept_name);

	return mpipe_erpc_server_run(erpc_server);
}
