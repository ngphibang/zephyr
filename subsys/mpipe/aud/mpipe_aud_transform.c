/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <string.h>

#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/util.h>

#include <zephyr/mpipe/mpipe_dispatch.h>
#include <zephyr/mpipe/mpipe_structure.h>
#include <zephyr/mpipe/mpipe_value.h>

#include <zephyr/mpipe/aud/mpipe_aud.h>
#include <zephyr/mpipe/aud/mpipe_aud_transform.h>

LOG_MODULE_REGISTER(mpipe_aud_transform, CONFIG_MPIPE_LOG_LEVEL);

/* The only sample width the transforms take: 32-bit PCM, and float values */
#define AUD_TRANSFORM_BIT_WIDTH 32U

static enum mpipe_aud_transform_channels aud_transform_channels(const struct mpipe_aud_transform *t,
								enum mpipe_pad_direction dir)
{
	if (t->ops->channels == NULL) {
		return MPIPE_AUD_TRANSFORM_CH_SAME;
	}

	return t->ops->channels(t, dir);
}

/* The channels of the pad in direction dir: the most, or any count up to it */
static int aud_transform_append_channels(const struct mpipe_aud_transform *t,
					 enum mpipe_pad_direction dir, struct mpipe_structure *out)
{
	struct mpipe_value most = MPIPE_VALUE_UINT(t->ops->max_channels);
	struct mpipe_value any = MPIPE_VALUE_UINT_RANGE(1U, t->ops->max_channels, 1U);
	bool fixed = (aud_transform_channels(t, dir) == MPIPE_AUD_TRANSFORM_CH_MAX);

	return mpipe_structure_append_value(out, MPIPE_CAPS_NUM_CHANNELS, fixed ? &most : &any);
}

/*
 * The pad capability: the format the pad carries, the sample rate and the
 * block duration open; the block length is checked once the format is fixed.
 */
static int aud_transform_template(const struct mpipe_aud_transform *t,
				  enum mpipe_pad_direction dir, struct mpipe_structure *out)
{
	bool interleaved;
	uint8_t media;
	int ret;

	t->ops->pad_format(t, dir, &media, &interleaved);

	ret = mpipe_structure_init_fields(
		out, media, MPIPE_CAPS_SAMPLE_RATE, MPIPE_TYPE_UINT_RANGE, t->ops->rate_min,
		t->ops->rate_max, 1U, MPIPE_CAPS_BIT_WIDTH, MPIPE_TYPE_UINT,
		AUD_TRANSFORM_BIT_WIDTH, MPIPE_CAPS_FRAME_INTERVAL, MPIPE_TYPE_UINT_RANGE, 1U,
		UINT32_MAX, 1U, MPIPE_CAPS_INTERLEAVED, MPIPE_TYPE_BOOLEAN, interleaved,
		MPIPE_CAPS_END);
	if (ret != 0) {
		return ret;
	}

	return aud_transform_append_channels(t, dir, out);
}

static int aud_transform_enum_caps(struct mpipe_pad *pad, uint32_t index,
				   const struct mpipe_structure *filter,
				   struct mpipe_structure *out)
{
	const struct mpipe_aud_transform *t =
		(const struct mpipe_aud_transform *)pad->object.container;
	struct mpipe_structure candidate;
	int ret;

	if (index > 0U) {
		return -ENOENT;
	}

	ret = aud_transform_template(t, pad->direction, &candidate);
	if (ret != 0) {
		return ret;
	}

	return mpipe_pad_enum_filter(&candidate, filter, out);
}

/*
 * The capability of the pad in direction dir for the capability in of the
 * other pad: the rate and the block duration cross unchanged, the channels as
 * the transform decides.
 */
static int aud_transform_transform_caps(struct mpipe_transform *self,
					enum mpipe_pad_direction dir,
					const struct mpipe_structure *in, uint32_t index,
					struct mpipe_structure *out)
{
	static const uint8_t fields[] = {MPIPE_CAPS_SAMPLE_RATE, MPIPE_CAPS_FRAME_INTERVAL};
	const struct mpipe_aud_transform *t = (const struct mpipe_aud_transform *)self;
	enum mpipe_pad_direction other = (dir == MPIPE_PAD_SRC) ? MPIPE_PAD_SINK : MPIPE_PAD_SRC;
	struct mpipe_structure templ;
	bool interleaved;
	uint8_t in_media;
	uint8_t media;
	int ret;

	if (index > 0U) {
		return -ENOENT;
	}

	if (in == NULL) {
		return -EINVAL;
	}

	if (mpipe_structure_is_any(in)) {
		return aud_transform_template(t, dir, out);
	}

	t->ops->pad_format(t, other, &in_media, &interleaved);
	if (in->media_type_id != in_media) {
		return -ENOENT;
	}

	t->ops->pad_format(t, dir, &media, &interleaved);

	ret = mpipe_structure_init_fields(&templ, media, MPIPE_CAPS_BIT_WIDTH, MPIPE_TYPE_UINT,
					  AUD_TRANSFORM_BIT_WIDTH, MPIPE_CAPS_INTERLEAVED,
					  MPIPE_TYPE_BOOLEAN, interleaved, MPIPE_CAPS_END);
	if (ret != 0) {
		return ret;
	}

	for (size_t i = 0U; i < ARRAY_SIZE(fields); i++) {
		ret = mpipe_structure_copy_field(in, &templ, fields[i]);
		if (ret != 0 && ret != -ENOENT) {
			return ret;
		}
	}

	if (aud_transform_channels(t, dir) == MPIPE_AUD_TRANSFORM_CH_SAME) {
		ret = mpipe_structure_copy_field(in, &templ, MPIPE_CAPS_NUM_CHANNELS);
		ret = (ret == -ENOENT) ? 0 : ret;
	} else {
		ret = aud_transform_append_channels(t, dir, &templ);
	}

	if (ret != 0) {
		return ret;
	}

	*out = templ;

	return 0;
}

static int aud_transform_set_caps(struct mpipe_transform *transform, enum mpipe_pad_direction dir,
				  const struct mpipe_structure *caps)
{
	struct mpipe_aud_transform *t = (struct mpipe_aud_transform *)transform;
	uint32_t channels;
	uint32_t interval;
	uint32_t samples;
	uint32_t rate;
	uint64_t prod;
	int ret;

	if (caps == NULL || !mpipe_structure_is_fixed(caps)) {
		return -EINVAL;
	}

	if (dir == MPIPE_PAD_SINK) {
		if (mpipe_aud_caps_get_uint(caps, MPIPE_CAPS_SAMPLE_RATE, &rate) != 0 ||
		    mpipe_aud_caps_get_uint(caps, MPIPE_CAPS_FRAME_INTERVAL, &interval) != 0 ||
		    mpipe_aud_caps_get_uint(caps, MPIPE_CAPS_NUM_CHANNELS, &channels) != 0) {
			return -EINVAL;
		}

		if (channels == 0U || channels > t->ops->max_channels) {
			return -EINVAL;
		}

		/* Samples of one channel in a block, 0 when the duration is not whole samples */
		prod = (uint64_t)rate * interval;
		samples = ((prod % USEC_PER_SEC) == 0U) ? (uint32_t)(prod / USEC_PER_SEC) : 0U;

		ret = t->ops->start(t, rate, samples, channels);
		if (ret != 0) {
			return ret;
		}

		t->samples = samples;
		t->channels = (uint8_t)channels;
		t->out_pool.config.size = t->ops->out_size(t);
	}

	return mpipe_transform_set_caps(transform, dir, caps);
}

/* Write into the pool downstream proposes, else into the element's own */
static int aud_transform_decide_buffer_pool(struct mpipe_transform *self,
					    struct mpipe_dispatch *query)
{
	struct mpipe_aud_transform *t = (struct mpipe_aud_transform *)self;
	int ret;

	self->out_pool = &t->out_pool;

	/* The pool that is adopted is given the count the query collected */
	if (query->pool != NULL) {
		ret = mpipe_buffer_pool_adopt(query->pool, &query->pool_cfg);
		if (ret == 0) {
			self->out_pool = query->pool;
		} else {
			LOG_WRN("The offered pool refused %u buffers (%d): using its own",
				query->pool_cfg.min_buffers, ret);
		}
	}

	return 0;
}

static int aud_transform_process_fn(struct mpipe_pad *pad, struct net_buf *in_buf,
				    struct net_buf **out_buf)
{
	struct mpipe_aud_transform *t = (struct mpipe_aud_transform *)pad->object.container;
	struct mpipe_buffer_pool *pool = t->transform.out_pool;
	struct mpipe_buffer_meta *meta;
	struct net_buf *out = NULL;
	uint32_t in_size;
	uint32_t out_size;
	int ret;

	*out_buf = NULL;

	if (t->samples == 0U || pool == NULL) {
		net_buf_unref(in_buf);
		return -EINVAL;
	}

	in_size = t->ops->in_size(t);
	out_size = t->ops->out_size(t);

	/* The transform takes whole blocks: the source never produces a short one */
	if (mpipe_buffer_get_meta(in_buf)->bytes_used != in_size) {
		LOG_ERR("Block of %u bytes, %u expected", mpipe_buffer_get_meta(in_buf)->bytes_used,
			in_size);
		net_buf_unref(in_buf);
		return -EINVAL;
	}

	ret = pool->acquire_buffer(pool, &out);
	if (ret != 0 || out == NULL) {
		LOG_WRN("No free output block, block dropped");
		net_buf_unref(in_buf);
		return -ENOBUFS;
	}

	if (out->size < out_size) {
		LOG_ERR("Output block of %u bytes, %u needed", out->size, out_size);
		net_buf_unref(out);
		net_buf_unref(in_buf);
		return -EMSGSIZE;
	}

	t->ops->run(t, in_buf->data, out->data);

	meta = mpipe_buffer_get_meta(out);
	meta->bytes_used = out_size;
	meta->pts = mpipe_buffer_get_meta(in_buf)->pts;
	out->len = (uint16_t)out_size;

	net_buf_unref(in_buf);
	*out_buf = out;

	return 0;
}

static int aud_transform_pool_acquire(struct mpipe_buffer_pool *pool, struct net_buf **buf)
{
	struct mpipe_buffer_meta *meta;
	struct net_buf *out;

	out = net_buf_alloc_len(pool->nb_pool, pool->config.size, K_NO_WAIT);
	if (out == NULL) {
		return -ENOBUFS;
	}

	meta = mpipe_buffer_get_meta(out);
	meta->pool = pool;
	meta->bytes_used = 0U;
	meta->pts = 0U;
	meta->driver_buf = NULL;
	meta->priv = NULL;
	out->len = 0U;

	*buf = out;

	return 0;
}

int mpipe_aud_transform_init(struct mpipe_aud_transform *t, uint8_t id, const char *name,
			     const struct mpipe_aud_transform_ops *ops,
			     struct net_buf_pool *nb_pool, uint16_t align, uint8_t buf_num)
{
	const struct mpipe_buffer_pool_config pool_req = {
		.size = 0U,
		.align = align,
		.min_buffers = 1U,
	};
	struct mpipe_transform *transform = &t->transform;
	int ret;

	/* The net_buf pool of the element is what bounds its output blocks */
	ARG_UNUSED(buf_num);

	__ASSERT_NO_MSG(t != NULL && ops != NULL);
	__ASSERT_NO_MSG(ops->pad_format != NULL && ops->start != NULL && ops->in_size != NULL &&
			ops->out_size != NULL && ops->run != NULL);

	ret = mpipe_transform_init(transform, id);
	if (ret != 0) {
		return ret;
	}

	mpipe_element_set_name(&transform->element, name);

	t->ops = ops;
	t->samples = 0U;
	t->channels = 0U;

	mpipe_buffer_pool_init(&t->out_pool);
	t->out_pool.nb_pool = nb_pool;
	(void)mpipe_buffer_pool_set_req_config(&t->out_pool, &pool_req);
	t->out_pool.acquire_buffer = aud_transform_pool_acquire;

	transform->mode = MPIPE_TRANSFORM_MODE_NORMAL;
	transform->out_pool = &t->out_pool;
	transform->set_caps = aud_transform_set_caps;
	transform->transform_caps = aud_transform_transform_caps;
	transform->decide_buffer_pool = aud_transform_decide_buffer_pool;
	transform->propose_buffer_pool = NULL;
	transform->sink_pad.process_fn = aud_transform_process_fn;
	transform->sink_pad.enum_caps_fn = aud_transform_enum_caps;
	transform->src_pad.enum_caps_fn = aud_transform_enum_caps;

	return 0;
}
