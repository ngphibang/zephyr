/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Client-side audio transform element for multi-core pipelines.
 * @ingroup mpipe_aud_transform_clients
 *
 * Extends the generic transform client with the audio calls of an RPC
 * channel to offload audio processing to a remote core.
 */

#ifndef ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_TRANSFORM_CLIENT_H_
#define ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_TRANSFORM_CLIENT_H_

/**
 * @defgroup mpipe_aud_transform_clients Transform Clients
 * @ingroup mpipe_aud
 * @brief Client-side audio transform elements.
 * @{
 */

#include <stdint.h>

#include <zephyr/mpipe/mpipe_pad.h>
#include <zephyr/mpipe/mpipe_transform.h>
#include <zephyr/mpipe/mpipe_transform_client.h>

#include <zephyr/mpipe/aud/mpipe_aud.h>
#include <zephyr/mpipe/aud/mpipe_aud_buffer_pool_client.h>
#include <zephyr/mpipe/aud/mpipe_aud_rpc.h>

/**
 * @brief Property keys of an audio transform client element.
 *
 * The element forwards remote property @c key (an @ref mpipe_aud_remote_prop
 * value) as element property @c MPIPE_PROP_AUD_REMOTE_BASE + @c key, with an
 * int32_t value, to the instance it opened. The element must be
 * initialized first, as it forwards to the instance it opened then.
 */
enum mpipe_prop_aud_transform_client {
	/** Base of the remote properties */
	MPIPE_PROP_AUD_REMOTE_BASE = MPIPE_PROP_TRANSFORM_LAST,
	/** @ref MPIPE_AUD_REMOTE_PROP_GAIN_PERCENT */
	MPIPE_PROP_AUD_REMOTE_GAIN_PERCENT =
		MPIPE_PROP_AUD_REMOTE_BASE + MPIPE_AUD_REMOTE_PROP_GAIN_PERCENT,
	/** @ref MPIPE_AUD_REMOTE_PROP_OUT_GAIN_PERCENT */
	MPIPE_PROP_AUD_REMOTE_OUT_GAIN_PERCENT =
		MPIPE_PROP_AUD_REMOTE_BASE + MPIPE_AUD_REMOTE_PROP_OUT_GAIN_PERCENT,
};

/**
 * @brief Client-side audio transform element structure.
 *
 * Extends @ref mpipe_transform_client with the audio calls of an RPC backend:
 * buffer, capability and format queries, cap transformation and run-time
 * properties. Processing, state changes and the end of stream go through the
 * channel of the base transform client.
 *
 * The channel opens one instance on the server; every audio call goes to
 * that instance, so several elements can each run their own on a single
 * server.
 *
 * The element owns the buffers on both pads, in two pools of its own that
 * allocate them when the pipeline starts, sized for the negotiated formats
 * and aligned as the remote asks, see @ref mpipe_aud_buffer_pool_client. The
 * remote reads and writes them at the addresses the element gives it, so
 * they must be in memory the remote reaches at the same address. The sink
 * pad proposes the input pool to upstream; a buffer that arrives from any
 * other pool, including the output pool of another such element, is copied
 * into one of its buffers before it is handed over.
 */
struct mpipe_aud_transform_client {
	/** Base transform client structure */
	struct mpipe_transform_client transform;
	/** Input buffer pool, the buffers the remote reads */
	struct mpipe_aud_buffer_pool_client in_pool;
	/** Output buffer pool, the buffers the remote writes */
	struct mpipe_aud_buffer_pool_client out_pool;
	/** Audio calls of the backend of the channel */
	const struct mpipe_aud_rpc_ops *ops;
};

/**
 * @brief Initialize a client-side audio transform element.
 *
 * Opens the channel, which opens its function on the server, then asks the
 * server what it needs of the buffers of that instance and sets up the two
 * pools with it. Once it returns, the element forwards the properties of
 * @ref mpipe_prop_aud_transform_client to that instance.
 *
 * @param atc Pointer to the element to initialize.
 * @param id Unique element identifier.
 * @param aud_channel Channel to the server and the audio calls of its
 *        backend, from mpipe_erpc_aud_channel_get() for instance. The
 *        channel is used by this element only.
 *
 * @retval 0 Success.
 * @retval -ENODEV The remote did not report what the buffers of the instance need.
 * @retval -ENOTSUP The alignment the remote needs does not fit in 16 bits.
 * @return Other negative errno from mpipe_transform_client_init() or from
 *         the server, which refuses a function it does not have.
 */
int mpipe_aud_transform_client_init(struct mpipe_aud_transform_client *atc, uint8_t id,
				    const struct mpipe_aud_rpc_channel *aud_channel);

/** @} */

#endif /* ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_TRANSFORM_CLIENT_H_ */
