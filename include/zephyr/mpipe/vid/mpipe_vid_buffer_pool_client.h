/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Client-side video buffer pool for multi-core pipelines.
 * @ingroup mpipe_vid_buffer_pool_clients
 *
 * Provides a lightweight buffer pool on the client (application) core
 * that pairs with a server-side pool over an RPC transport.
 */

#ifndef ZEPHYR_INCLUDE_MPIPE_VID_MPIPE_VID_BUFFER_POOL_CLIENT_H_
#define ZEPHYR_INCLUDE_MPIPE_VID_MPIPE_VID_BUFFER_POOL_CLIENT_H_

/**
 * @defgroup mpipe_vid_buffer_pool_clients Buffer Pool Clients
 * @ingroup mpipe_vid
 * @brief Client-side video buffer pool helpers.
 * @{
 */

#include <zephyr/kernel.h>

#include <zephyr/mpipe/mpipe_buffer.h>

struct video_buffer;

/**
 * @brief Client-side video buffer pool structure.
 *
 * Extends @ref mpipe_buffer_pool with a FIFO for buffer recycling on
 * the client core of a multi-core pipeline.
 */
struct mpipe_vid_buffer_pool_client {
	/** Base buffer pool structure */
	struct mpipe_buffer_pool pool;
	/** FIFO of the video buffers not wrapped in a net_buf at the moment */
	struct k_fifo fifo;
	/**
	 * Set while the pool is being stopped and until it starts again: a video
	 * buffer that comes back then is released, not recycled.
	 */
	atomic_t flushing;
	/**
	 * The video buffers the pool allocated when it last started. One that
	 * comes back and is not among them was handed out before a stop: it has
	 * the size of an earlier format, and is released, not recycled.
	 */
	struct video_buffer *vbufs[CONFIG_VIDEO_BUFFER_POOL_NUM_MAX];
	/** Number of entries of @ref vbufs in use */
	uint8_t vbuf_count;
	/**
	 * Held by the stop while it sets @ref flushing, and by the release of a
	 * buffer while it decides and puts the buffer in @ref fifo. A buffer then
	 * cannot land in the FIFO after the stop has emptied it.
	 */
	struct k_spinlock lock;
};

/**
 * @brief Initialize a client-side video buffer pool.
 *
 * @param pool Pointer to the @ref mpipe_buffer_pool to initialize.
 */
void mpipe_vid_buffer_pool_client_init(struct mpipe_buffer_pool *pool);

/** @} */

#endif /* ZEPHYR_INCLUDE_MPIPE_VID_MPIPE_VID_BUFFER_POOL_CLIENT_H_ */
