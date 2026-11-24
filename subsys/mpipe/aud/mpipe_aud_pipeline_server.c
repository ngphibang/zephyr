/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>

#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <zephyr/mpipe/mpipe_structure.h>
#include <zephyr/mpipe/aud/mpipe_aud.h>
#include <zephyr/mpipe/aud/mpipe_aud_pipeline_server.h>

LOG_MODULE_REGISTER(mpipe_aud_pipeline_server, CONFIG_MPIPE_LOG_LEVEL);

/* Bytes of one block of a format, 0 when the layout is not known here */
static uint32_t aud_server_block_size(const struct mpipe_aud_format *fmt)
{
	uint64_t prod = (uint64_t)fmt->sample_rate * fmt->frame_interval;
	uint32_t channels = fmt->channels;
	uint32_t samples;

	if ((prod % USEC_PER_SEC) != 0U) {
		return 0U;
	}

	samples = (uint32_t)(prod / USEC_PER_SEC);

	switch (fmt->format) {
	case AUDIO_FORMAT_PCM:
		return samples * DIV_ROUND_UP(fmt->bit_width, BITS_PER_BYTE) * channels;
	case AUDIO_FORMAT_FFT:
		/* Bins from DC to Nyquist, a float pair each, channel after channel */
		return (samples / 2U + 1U) * 2U * (uint32_t)sizeof(float) * channels;
	case AUDIO_FORMAT_MFCC:
#if defined(CONFIG_MPIPE_AUD_MFCC)
		return (samples / CONFIG_MPIPE_AUD_MFCC_HOP_LEN) * CONFIG_MPIPE_AUD_MFCC_CEPSTRA *
		       (uint32_t)sizeof(float) * channels;
#else
		return 0U;
#endif
	default:
		return 0U;
	}
}

/* The capability of one fixed format, as the pipeline negotiates with */
static int aud_server_format_to_structure(const struct mpipe_aud_format *fmt,
					  struct mpipe_structure *out)
{
	struct mpipe_value value;
	uint8_t media;
	int ret;

	if (fmt->format == AUDIO_FORMAT_PCM) {
		media = MPIPE_MEDIA_AUDIO_PCM;
	} else if (fmt->format == AUDIO_FORMAT_FFT) {
		media = MPIPE_MEDIA_AUDIO_FFT;
	} else {
		return -EINVAL;
	}

	ret = mpipe_structure_init_fields(out, media, MPIPE_CAPS_SAMPLE_RATE, MPIPE_TYPE_UINT,
					  fmt->sample_rate, MPIPE_CAPS_BIT_WIDTH, MPIPE_TYPE_UINT,
					  fmt->bit_width, MPIPE_CAPS_NUM_CHANNELS, MPIPE_TYPE_UINT,
					  fmt->channels, MPIPE_CAPS_FRAME_INTERVAL, MPIPE_TYPE_UINT,
					  fmt->frame_interval, MPIPE_CAPS_END);
	if (ret != 0) {
		return ret;
	}

	value = (struct mpipe_value)MPIPE_VALUE_BOOLEAN(fmt->interleaved);

	return mpipe_structure_append_value(out, MPIPE_CAPS_INTERLEAVED, &value);
}

static int aud_server_caps_to_structure(const struct audio_caps *caps, struct mpipe_structure *out)
{
	int ret;

	ret = mpipe_aud_enum_caps(caps, 0U, NULL, out);

	return (ret == -ENOENT) ? -EINVAL : ret;
}

static int aud_server_structure_to_caps(const struct mpipe_structure *caps, struct audio_caps *out)
{
	if (mpipe_structure_is_any(caps)) {
		return -ENOTSUP;
	}

	return (mpipe_aud_caps_from_structure(caps, out) != 0) ? -ENOTSUP : 0;
}

int mpipe_aud_pipeline_server_get_buf_caps(struct mpipe_pipeline_server *server,
					   enum mpipe_pad_direction direction, uint8_t *min_buffers,
					   uint16_t *buf_align)
{
	struct mpipe_buffer_pool_config cfg;
	int ret;

	ret = mpipe_pipeline_server_get_pool_config(server, direction, &cfg);
	if (ret != 0) {
		return ret;
	}

	*min_buffers = cfg.min_buffers;
	*buf_align = cfg.align;

	return 0;
}

int mpipe_aud_pipeline_server_get_format_caps(struct mpipe_pipeline_server *server,
					      enum mpipe_pad_direction direction, uint8_t ind,
					      struct audio_caps *caps)
{
	struct mpipe_structure st;
	int ret;

	ret = mpipe_pipeline_server_enum_caps(server, direction, ind, &st);
	if (ret != 0) {
		return ret;
	}

	ret = aud_server_structure_to_caps(&st, caps);
	if (ret == -ENOTSUP) {
		LOG_ERR("The served pipeline states no audio format: add a caps filter");
	}

	return ret;
}

int mpipe_aud_pipeline_server_set_format(struct mpipe_pipeline_server *server,
					 struct mpipe_aud_format *fmt)
{
	enum mpipe_pad_direction direction = fmt->direction;
	struct mpipe_buffer_pool_config cfg;
	struct mpipe_structure st;
	uint32_t size;
	int ret;

	if (direction != MPIPE_PAD_SINK && direction != MPIPE_PAD_SRC) {
		return -EINVAL;
	}

	if (fmt->sample_rate == 0U || fmt->bit_width == 0U || fmt->channels == 0U) {
		return -EINVAL;
	}

	ret = aud_server_format_to_structure(fmt, &st);
	if (ret != 0) {
		return ret;
	}

	size = aud_server_block_size(fmt);
	if (size == 0U) {
		return -ENOTSUP;
	}

	ret = mpipe_pipeline_server_set_caps(server, direction, &st);
	if (ret != 0) {
		return ret;
	}

	(void)mpipe_pipeline_server_get_pool_config(server, direction, &cfg);

	/* Whole cache lines, so that maintaining a buffer touches no neighbor */
	fmt->size = ROUND_UP(size, MAX(cfg.align, 1U));

	return 0;
}

int mpipe_aud_pipeline_server_transform_cap(struct mpipe_pipeline_server *server,
					    enum mpipe_pad_direction direction, uint16_t ind,
					    const struct audio_caps *caps,
					    struct audio_caps *other_caps)
{
	struct mpipe_structure in;
	struct mpipe_structure out;
	int ret;

	ret = aud_server_caps_to_structure(caps, &in);
	if (ret != 0) {
		return ret;
	}

	ret = mpipe_pipeline_server_transform_caps(server, direction, ind, &in, &out);
	if (ret != 0) {
		return ret;
	}

	return aud_server_structure_to_caps(&out, other_caps);
}
