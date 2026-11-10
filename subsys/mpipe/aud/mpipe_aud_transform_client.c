/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <string.h>

#include <zephyr/cache.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <zephyr/mpipe/mpipe_buffer.h>
#include <zephyr/mpipe/mpipe_structure.h>
#include <zephyr/mpipe/aud/mpipe_aud.h>
#include <zephyr/mpipe/aud/mpipe_aud_buffer_pool_client.h>
#include <zephyr/mpipe/aud/mpipe_aud_transform_client.h>

LOG_MODULE_REGISTER(mpipe_aud_transform_client, CONFIG_MPIPE_LOG_LEVEL);

/*
 * The remote answers with audio_caps, each standing for several fixed
 * capabilities: walk them until the one at index
 */
static int mpipe_aud_transform_client_enum(struct mpipe_aud_transform_client *atc,
					   enum mpipe_pad_direction direction,
					   const struct mpipe_structure *in, uint32_t index,
					   const struct mpipe_structure *filter,
					   struct mpipe_structure *out)
{
	struct audio_caps in_caps;
	struct audio_caps caps;
	uint32_t first = 0U;

	if (in != NULL && mpipe_aud_caps_from_structure(in, &in_caps) != 0) {
		return -ENOENT;
	}

	for (uint32_t ind = 0U; ind <= UINT8_MAX; ind++) {
		uint32_t count;
		int32_t ret;

		memset(&caps, 0, sizeof(caps));

		if (in == NULL) {
			ret = atc->ops->get_format_caps(atc->transform.channel, direction,
							(uint8_t)ind, &caps);
		} else {
			ret = atc->ops->transform_cap(atc->transform.channel, direction,
						      (uint16_t)ind, &in_caps, &caps);
		}

		if (ret != 0) {
			return -ENOENT;
		}

		/* The fixed capabilities of this entry, one per sample rate and bit width */
		count = (uint32_t)__builtin_popcount(caps.supported_sample_rates) *
			(uint32_t)__builtin_popcount(caps.supported_bit_widths);
		if (index < first + count) {
			return mpipe_aud_enum_caps(&caps, index - first, filter, out);
		}

		first += count;
	}

	return -ENOENT;
}

static int mpipe_aud_transform_client_enum_caps(struct mpipe_pad *pad, uint32_t index,
						const struct mpipe_structure *filter,
						struct mpipe_structure *out)
{
	struct mpipe_aud_transform_client *atc =
		(struct mpipe_aud_transform_client *)pad->object.container;

	if (pad->direction != MPIPE_PAD_SINK && pad->direction != MPIPE_PAD_SRC) {
		return -EINVAL;
	}

	return mpipe_aud_transform_client_enum(atc, pad->direction, NULL, index, filter, out);
}

/*
 * Ask the remote what the buffers of one direction need. The element reaches
 * its server from the first start of its pipeline only, so this is asked with
 * the format, when the pool is about to be negotiated.
 */
static int mpipe_aud_transform_client_probe_pool(struct mpipe_aud_transform_client *atc,
						 enum mpipe_pad_direction direction,
						 struct mpipe_buffer_pool *pool)
{
	struct mpipe_buffer_pool_config req = {0};
	uint32_t align;
	int ret;

	ret = atc->ops->get_buf_caps(atc->transform.channel, direction, &req.min_buffers,
				     &req.align);
	if (ret != 0) {
		LOG_ERR("Unable to retrieve the buffer needs of the remote (%d)", ret);
		return -ENODEV;
	}

	/*
	 * A buffer shares no cache line of either core with its neighbours, so
	 * that each core can flush and invalidate it around a call. The remote
	 * gives its own line size, and the larger of the two lines holds both.
	 */
	align = MAX(MAX((uint32_t)req.align, 1U),
		    MAX((uint32_t)sys_cache_data_line_size_get(), 1U));
	if (align > UINT16_MAX) {
		return -ENOTSUP;
	}

	req.align = (uint16_t)align;
	req.min_buffers = MAX(req.min_buffers, 1U);

	/* The floor every run starts from: a stop restores it */
	return mpipe_buffer_pool_set_req_config(pool, &req);
}

static int mpipe_aud_transform_client_set_caps(struct mpipe_transform *transform,
					       enum mpipe_pad_direction direction,
					       const struct mpipe_structure *caps)
{
	struct mpipe_aud_transform_client *atc = (struct mpipe_aud_transform_client *)transform;
	struct mpipe_buffer_pool *pool;
	struct mpipe_aud_format fmt = {
		.direction = direction,
	};
	const struct mpipe_value *value;
	int ret;

	if (caps == NULL || !mpipe_structure_is_fixed(caps)) {
		return -EINVAL;
	}

	if (direction == MPIPE_PAD_SINK) {
		pool = transform->in_pool;
	} else if (direction == MPIPE_PAD_SRC) {
		pool = transform->out_pool;
	} else {
		LOG_ERR("Pad direction is invalid");
		return -EINVAL;
	}

	if (caps->media_type_id == MPIPE_MEDIA_AUDIO_PCM) {
		fmt.format = AUDIO_FORMAT_PCM;
	} else if (caps->media_type_id == MPIPE_MEDIA_AUDIO_FFT) {
		fmt.format = AUDIO_FORMAT_FFT;
	} else {
		return -EINVAL;
	}

	ret = mpipe_aud_caps_get_uint(caps, MPIPE_CAPS_SAMPLE_RATE, &fmt.sample_rate);
	if (ret == 0) {
		ret = mpipe_aud_caps_get_uint(caps, MPIPE_CAPS_BIT_WIDTH, &fmt.bit_width);
	}
	if (ret == 0) {
		ret = mpipe_aud_caps_get_uint(caps, MPIPE_CAPS_NUM_CHANNELS, &fmt.channels);
	}
	if (ret == 0) {
		ret = mpipe_aud_caps_get_uint(caps, MPIPE_CAPS_FRAME_INTERVAL, &fmt.frame_interval);
	}
	if (ret != 0) {
		return ret;
	}

	value = mpipe_structure_get_value(caps, MPIPE_CAPS_INTERLEAVED);
	fmt.interleaved = (value != NULL) ? mpipe_value_get_boolean(value) : false;

	ret = atc->ops->set_format(atc->transform.channel, &fmt);
	if (ret != 0 || fmt.size == 0U) {
		LOG_ERR("Unable to set format: dir=%d format=%u rate=%u width=%u ch=%u", direction,
			fmt.format, fmt.sample_rate, fmt.bit_width, fmt.channels);
		return (ret != 0) ? ret : -EINVAL;
	}

	/* The floor the run starts from, and what a stop restores */
	ret = mpipe_aud_transform_client_probe_pool(atc, direction, pool);
	if (ret != 0) {
		return ret;
	}

	/*
	 * Whole alignment units, which are whole cache lines of both cores, see
	 * mpipe_aud_transform_client_probe_pool(): the server invalidates and
	 * flushes the buffer to its end.
	 */
	pool->config.size = ROUND_UP(fmt.size, MAX(pool->config.align, 1U));

	/* Set pad's caps only when everything is OK */
	return mpipe_pad_set_caps(
		direction == MPIPE_PAD_SRC ? &transform->src_pad : &transform->sink_pad, caps);
}

static int mpipe_aud_transform_client_transform_caps(struct mpipe_transform *self,
						     enum mpipe_pad_direction direction,
						     const struct mpipe_structure *in,
						     uint32_t index, struct mpipe_structure *out)
{
	struct mpipe_aud_transform_client *atc = (struct mpipe_aud_transform_client *)self;

	if (direction != MPIPE_PAD_SINK && direction != MPIPE_PAD_SRC) {
		return -EINVAL;
	}

	if (in == NULL) {
		return -ENOENT;
	}

	return mpipe_aud_transform_client_enum(atc, direction, in, index, NULL, out);
}

/* The element's properties: the remote ones, forwarded to the instance it opened */
static int mpipe_aud_transform_client_set_property(struct mpipe_object *obj, uint32_t key,
						   const void *val)
{
	struct mpipe_aud_transform_client *atc = (struct mpipe_aud_transform_client *)obj;
	int ret;

	if (key < (uint32_t)MPIPE_PROP_AUD_REMOTE_BASE) {
		return -ENOTSUP;
	}

	/* A remote property is an integer, passed by value with MPIPE_PROP_INT() */
	ret = atc->ops->set_property(atc->transform.channel,
				     key - (uint32_t)MPIPE_PROP_AUD_REMOTE_BASE,
				     (int32_t)POINTER_TO_INT(val));
	if (ret != 0) {
		LOG_ERR("Remote refused property 0x%x = %d (%d)",
			key - (uint32_t)MPIPE_PROP_AUD_REMOTE_BASE, (int)POINTER_TO_INT(val), ret);
	}

	return ret;
}

static int mpipe_aud_transform_client_get_property(struct mpipe_object *obj, uint32_t key,
						   void *val)
{
	struct mpipe_aud_transform_client *atc = (struct mpipe_aud_transform_client *)obj;

	if (key < (uint32_t)MPIPE_PROP_AUD_REMOTE_BASE || val == NULL) {
		return -ENOTSUP;
	}

	return atc->ops->get_property(atc->transform.channel,
				      key - (uint32_t)MPIPE_PROP_AUD_REMOTE_BASE, (int32_t *)val);
}

int mpipe_aud_transform_client_init(struct mpipe_aud_transform_client *atc, uint8_t id,
				    const struct mpipe_aud_rpc_channel *aud_channel)
{
	__ASSERT_NO_MSG(atc != NULL);
	__ASSERT_NO_MSG(aud_channel != NULL && aud_channel->channel != NULL &&
			aud_channel->ops != NULL);

	struct mpipe_element *self = &atc->transform.transform.element;
	struct mpipe_transform *transform = &atc->transform.transform;
	int ret;

	atc->transform.channel = aud_channel->channel;
	atc->ops = aud_channel->ops;

	/* The server is not called here: the element opens its channel at its first start */
	ret = mpipe_transform_client_init(&atc->transform, id);
	if (ret != 0) {
		return ret;
	}

	mpipe_element_set_name(self, "aud_transform_client");

	transform->in_pool = &atc->in_pool.pool;
	transform->out_pool = &atc->out_pool.pool;

	/*
	 * The pools are this element's: the remote says what its buffers need
	 * when the format is applied.
	 */
	mpipe_aud_buffer_pool_client_init(transform->in_pool);
	mpipe_aud_buffer_pool_client_init(transform->out_pool);

	transform->sink_pad.enum_caps_fn = mpipe_aud_transform_client_enum_caps;
	transform->src_pad.enum_caps_fn = mpipe_aud_transform_client_enum_caps;
	transform->set_caps = mpipe_aud_transform_client_set_caps;
	transform->transform_caps = mpipe_aud_transform_client_transform_caps;

	self->object.set_property = mpipe_aud_transform_client_set_property;
	self->object.get_property = mpipe_aud_transform_client_get_property;

	return 0;
}
