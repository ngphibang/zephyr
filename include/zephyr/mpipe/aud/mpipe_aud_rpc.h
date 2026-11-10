/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Audio calls of the audio client elements.
 * @ingroup mpipe_aud_transform_clients
 */

#ifndef ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_RPC_H_
#define ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_RPC_H_

/**
 * @addtogroup mpipe_aud_transform_clients
 * @{
 */

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/audio/audio_caps.h>

#include <zephyr/mpipe/mpipe_pad.h>
#include <zephyr/mpipe/mpipe_rpc_channel.h>

/**
 * @brief Run-time parameters of the remote instances.
 *
 * The keys an audio client element sets and reads on the instance it opened.
 * Every value is an int32_t. The server refuses the keys the instance does
 * not have with -ENOTSUP.
 */
enum mpipe_aud_remote_prop {
	/**
	 * Gain of the first gain of a pipeline, in percent, 0 to 10000. 100,
	 * unity, is the value of a new instance. It applies from the next
	 * block.
	 */
	MPIPE_AUD_REMOTE_PROP_GAIN_PERCENT = 0,
	/**
	 * Gain of the second gain of a pipeline, as
	 * @ref MPIPE_AUD_REMOTE_PROP_GAIN_PERCENT.
	 */
	MPIPE_AUD_REMOTE_PROP_OUT_GAIN_PERCENT = 1,
};

/**
 * @brief Audio format of one direction of a remote instance.
 *
 * One fixed format, as @c struct video_format is for the video client
 * elements: the client sets every field but the size, which the server sets.
 */
struct mpipe_aud_format {
	/** Pad the format is that of: @ref MPIPE_PAD_SINK or @ref MPIPE_PAD_SRC */
	enum mpipe_pad_direction direction;
	/** Sample format, an AUDIO_FORMAT_* value */
	uint8_t format;
	/** Sample rate in Hz */
	uint32_t sample_rate;
	/** Bits per sample */
	uint32_t bit_width;
	/** Number of channels */
	uint32_t channels;
	/** Duration of one buffer in microseconds */
	uint32_t frame_interval;
	/** True when the samples of the channels are interleaved */
	bool interleaved;
	/**
	 * Bytes one buffer in that format uses, rounded up to the alignment of
	 * the buffers. Set by the server.
	 */
	uint32_t size;
};

/**
 * @brief Audio calls an audio client element makes to its server
 *
 * The channel carries what every client element calls: the opening of its
 * function, the buffers it processes, the states and the end of stream. What
 * is audio goes through these functions, which an RPC backend implements once
 * for all the audio client elements; each takes the channel of the element
 * that calls, and runs on the instance the channel opened.
 */
struct mpipe_aud_rpc_ops {
	/**
	 * @brief Get what the server needs of the buffers of one direction
	 *
	 * The buffers are the client's: the server reads and writes them at
	 * the addresses the processing call gives it.
	 *
	 * @param channel Channel of the client element
	 * @param direction Pad the buffers go through, see @ref mpipe_pad_direction
	 * @param[out] min_buffers Buffers the server holds at once
	 * @param[out] buf_align Alignment, in bytes, the server needs of the
	 *             start and the size of each buffer: its cache line
	 *
	 * @return 0 on success, a negative errno on failure
	 */
	int (*get_buf_caps)(struct mpipe_rpc_channel *channel, enum mpipe_pad_direction direction,
			    uint8_t *min_buffers, uint16_t *buf_align);
	/**
	 * @brief Enumerate the capabilities of one direction
	 *
	 * @param channel Channel of the client element
	 * @param direction Pad the capabilities are those of
	 * @param ind Index to iterate through the capabilities
	 * @param[out] caps Audio capabilities at @p ind
	 *
	 * @return 0 on success, a negative errno on failure or past the last one
	 */
	int (*get_format_caps)(struct mpipe_rpc_channel *channel,
			       enum mpipe_pad_direction direction, uint8_t ind,
			       struct audio_caps *caps);
	/**
	 * @brief Set the audio format of one direction
	 *
	 * @param channel Channel of the client element
	 * @param[in,out] fmt Format to apply, in the direction it names; the
	 *                server sets its size
	 *
	 * @return 0 on success, a negative errno on failure
	 */
	int (*set_format)(struct mpipe_rpc_channel *channel, struct mpipe_aud_format *fmt);
	/**
	 * @brief Transform capabilities to the opposite pad
	 *
	 * @param channel Channel of the client element
	 * @param direction Pad to transform to
	 * @param ind Index to iterate through the transformed capabilities
	 * @param caps Audio capabilities on the other pad
	 * @param[out] other_caps Transformed audio capabilities
	 *
	 * @return 0 on success, a negative errno on failure or past the last one
	 */
	int (*transform_cap)(struct mpipe_rpc_channel *channel, enum mpipe_pad_direction direction,
			     uint16_t ind, const struct audio_caps *caps,
			     struct audio_caps *other_caps);
	/**
	 * @brief Set one run-time property of the instance
	 *
	 * @param channel Channel of the client element
	 * @param key Property, an @ref mpipe_aud_remote_prop value
	 * @param value Value to set
	 *
	 * @retval 0 Success
	 * @retval -ENOTSUP The instance has no such property
	 * @retval -EINVAL The value is out of the range of the property
	 * @return Another negative errno on failure
	 */
	int (*set_property)(struct mpipe_rpc_channel *channel, uint32_t key, int32_t value);
	/**
	 * @brief Read one run-time property of the instance
	 *
	 * @param channel Channel of the client element
	 * @param key Property, an @ref mpipe_aud_remote_prop value
	 * @param[out] value Value of the property
	 *
	 * @retval 0 Success
	 * @retval -ENOTSUP The instance has no such property
	 * @return Another negative errno on failure
	 */
	int (*get_property)(struct mpipe_rpc_channel *channel, uint32_t key, int32_t *value);
};

/**
 * @brief What an audio client element calls its server through
 *
 * An RPC backend, or the application, gives an audio client element both:
 * the channel, opened on the function the element runs, and the audio calls
 * that go with that channel.
 */
struct mpipe_aud_rpc_channel {
	/** Channel to the server */
	struct mpipe_rpc_channel *channel;
	/** Audio calls of the backend the channel is from */
	const struct mpipe_aud_rpc_ops *ops;
};

/** @} */

#endif /* ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_RPC_H_ */
