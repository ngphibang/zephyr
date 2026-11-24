/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Audio block transform base of the Multimedia Pipeline.
 * @ingroup mpipe_aud_transforms
 */

#ifndef ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_TRANSFORM_H_
#define ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_TRANSFORM_H_

/**
 * @defgroup mpipe_aud_transforms Audio block transforms
 * @ingroup mpipe_aud
 * @brief Base of the elements that turn a block of PCM into another representation.
 *
 * A transform takes whole blocks of 32-bit PCM (or of the representation of
 * another transform) and writes a block of a different size, so it owns an
 * output pool. The sample rate and the block duration cross unchanged. The
 * base does the capability negotiation, the buffer pool decision and the
 * block loop; an element supplies only its @ref mpipe_aud_transform_ops, for
 * example the FFT, the inverse FFT and the MFCC elements.
 * @{
 */

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/net_buf.h>

#include <zephyr/mpipe/mpipe_buffer.h>
#include <zephyr/mpipe/mpipe_pad.h>
#include <zephyr/mpipe/mpipe_structure.h>
#include <zephyr/mpipe/mpipe_transform.h>

/** How the channel count of a pad follows the one of the other pad */
enum mpipe_aud_transform_channels {
	/** The pad carries the channels of the other pad */
	MPIPE_AUD_TRANSFORM_CH_SAME,
	/** The pad takes any count from 1 to the most the transform handles */
	MPIPE_AUD_TRANSFORM_CH_ANY,
	/** The pad carries the most channels the transform handles, whatever the other pad */
	MPIPE_AUD_TRANSFORM_CH_MAX,
};

struct mpipe_aud_transform;

/** What an element supplies to the audio transform base */
struct mpipe_aud_transform_ops {
	/** Lowest sample rate the transform takes, in Hz */
	uint32_t rate_min;
	/** Highest sample rate the transform takes, in Hz */
	uint32_t rate_max;
	/** Most channels of a block */
	uint8_t max_channels;

	/**
	 * @brief Media and layout of the pad in direction @p dir.
	 *
	 * @param t The transform.
	 * @param dir Direction of the pad.
	 * @param[out] media Media type of the pad.
	 * @param[out] interleaved True if the channels share the block, sample by sample.
	 */
	void (*pad_format)(const struct mpipe_aud_transform *t, enum mpipe_pad_direction dir,
			   uint8_t *media, bool *interleaved);

	/**
	 * @brief How the channels of the pad in direction @p dir are decided, optional.
	 *
	 * When NULL the channels cross unchanged.
	 */
	enum mpipe_aud_transform_channels (*channels)(const struct mpipe_aud_transform *t,
						      enum mpipe_pad_direction dir);

	/**
	 * @brief Check the negotiated input and prepare the transform for it.
	 *
	 * Called when the sink caps are fixed, with the sample count of a block
	 * of one channel (0 when the duration is not a whole number of samples)
	 * and the channel count, already checked against max_channels. The
	 * fields of @p t are not set yet.
	 *
	 * @retval 0 Success.
	 * @retval -EINVAL The block is not one the transform takes.
	 */
	int (*start)(struct mpipe_aud_transform *t, uint32_t rate, uint32_t samples,
		     uint32_t channels);

	/** Bytes of an input block, from the fields of @p t */
	uint32_t (*in_size)(const struct mpipe_aud_transform *t);

	/** Bytes of an output block, from the fields of @p t */
	uint32_t (*out_size)(const struct mpipe_aud_transform *t);

	/** Transform one block; both buffers are of the sizes above */
	void (*run)(struct mpipe_aud_transform *t, const void *in, void *out);
};

/** Audio block transform, to be the first member of the element */
struct mpipe_aud_transform {
	/** Base transform element */
	struct mpipe_transform transform;
	/** Pool of the output blocks, used when downstream proposes none */
	struct mpipe_buffer_pool out_pool;
	/** What the element supplies */
	const struct mpipe_aud_transform_ops *ops;
	/** Samples of one channel in a block, 0 until negotiated */
	uint32_t samples;
	/** Channels of the input, 0 until negotiated */
	uint8_t channels;
};

/**
 * @brief Initialize an audio block transform.
 *
 * @param t The transform.
 * @param id Identifier of the element in its pipeline.
 * @param name Name of the element.
 * @param ops What the element supplies; must outlive @p t.
 * @param nb_pool Pool of the output blocks of the elements of this kind.
 * @param align Alignment of the output blocks.
 * @param buf_num Most output blocks.
 *
 * @retval 0 Success.
 */
int mpipe_aud_transform_init(struct mpipe_aud_transform *t, uint8_t id, const char *name,
			     const struct mpipe_aud_transform_ops *ops,
			     struct net_buf_pool *nb_pool, uint16_t align, uint8_t buf_num);

/** @} */

#endif /* ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_TRANSFORM_H_ */
