/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Client-side audio buffer pool for multi-core pipelines.
 * @ingroup mpipe_aud_buffer_pool_clients
 *
 * Allocates the buffers an audio transform client hands to a server on
 * another core, in memory both cores reach.
 */

#ifndef ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_BUFFER_POOL_CLIENT_H_
#define ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_BUFFER_POOL_CLIENT_H_

/**
 * @defgroup mpipe_aud_buffer_pool_clients Buffer Pool Clients
 * @ingroup mpipe_aud
 * @brief Client-side audio buffer pool helpers.
 * @{
 */

#include <zephyr/kernel.h>

#include <zephyr/mpipe/mpipe_buffer.h>

/**
 * @brief Client-side audio buffer pool structure.
 *
 * The pool owns its buffers: a memory slab over a slice of
 * @kconfig{CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_POOL_SIZE} bytes, one of
 * @kconfig{CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_POOL_COUNT}, given at init.
 * Starting the pool lays out @ref mpipe_buffer_pool_config::min_buffers
 * blocks of the configured size, rounded up to the alignment, in that slice.
 * The start fails when the blocks do not fit, when the alignment exceeds
 * @kconfig{CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_ALIGN_MAX}, or when a buffer
 * of the previous run is still in use. An acquire never waits: it fails with
 * -ENOBUFS when every block is in use.
 *
 * With @kconfig{CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_ZEPHYR_REGION}, the slices
 * are in the memory region named by
 * @kconfig{CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_ZEPHYR_REGION_NAME}, which must
 * be memory the server reaches at the same address.
 */
struct mpipe_aud_buffer_pool_client {
	/** Base buffer pool structure */
	struct mpipe_buffer_pool pool;
	/** Blocks of the buffers, laid out again at each start */
	struct k_mem_slab slab;
	/** Slice of the store backing the slab, NULL when none was left */
	uint8_t *slice;
};

/**
 * @brief Initialize a client-side audio buffer pool.
 *
 * The owner sets the size, the alignment and the buffer count the pool
 * requires with mpipe_buffer_pool_set_req_config() before the pool is
 * started.
 *
 * @param pool Pointer to the @ref mpipe_buffer_pool to initialize.
 */
void mpipe_aud_buffer_pool_client_init(struct mpipe_buffer_pool *pool);

/** @} */

#endif /* ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_BUFFER_POOL_CLIENT_H_ */
