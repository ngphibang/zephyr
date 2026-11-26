/*
 * Copyright 2025 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Audio buffer pool header file.
 * @ingroup mpipe_aud_buffer_pools
 */

#ifndef ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_BUFFER_POOL_H_
#define ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_BUFFER_POOL_H_

/**
 * @defgroup mpipe_aud_buffer_pools Buffer Pools
 * @ingroup mpipe_aud
 * @brief Audio buffer pool helpers.
 * @{
 */

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include <zephyr/mpipe/mpipe_buffer.h>
#include <zephyr/mpipe/aud/mpipe_aud.h>

/** @cond INTERNAL_HIDDEN */

/*
 * Slab of the audio elements of a pipeline node: defined by the element
 * producing the blocks, used by the sink of the same pipeline.
 */
#define Z_MPIPE_AUD_DT_SLAB(node_id) _CONCAT(mpipe_aud_dt_slab_, DT_DEP_ORD(DT_PARENT(node_id)))

/** @endcond */

/**
 * @struct mpipe_aud_buffer_pool
 * @brief Audio buffer pool structure
 *
 * This structure manages memory allocation and buffer handling for audio
 * data processing within the plugin. The blocks come from one static store,
 * cut into @kconfig{CONFIG_MPIPE_AUD_BUFFER_POOL_COUNT} slices of
 * @kconfig{CONFIG_MPIPE_AUD_BUFFER_POOL_SZ_MAX} times
 * @kconfig{CONFIG_MPIPE_AUD_BUFFER_POOL_NUM_MAX} bytes. A slice belongs to
 * the memory slab the application provides, for as long as the program runs,
 * so the pools that share a slab share a slice, and a pool initialized again
 * over the same slab finds its slice.
 */
struct mpipe_aud_buffer_pool {
	/** Base buffer pool structure */
	struct mpipe_buffer_pool pool;
	/** Pointer to the associated audio device */
	const struct device *aud_dev;
	/** Memory slab for efficient buffer allocation */
	struct k_mem_slab *mem_slab;
	/**
	 * Per-chunk pointers into the mem_slab backing buffer. Bounded by the
	 * same Kconfig that sizes the pool, so the table needs no allocation.
	 */
	void *blocks[CONFIG_MPIPE_AUD_BUFFER_POOL_NUM_MAX];
	/**
	 * Set while the pool is being stopped and until it starts again: a read
	 * of the device that fails then reports the stop, not an error.
	 */
	atomic_t flushing;
};

/**
 * @brief Initialize an audio buffer pool
 *
 * This function initializes the audio buffer pool with default
 * values and sets up the function pointers.
 *
 * The pool hands its blocks over, through @ref mpipe_aud_buffer_pool_hand_over, to the
 * memory slab it was given: an audio driver configured with that slab, as
 * @c i2s_write() is, frees them itself.
 *
 * @param pool Pointer to the buffer pool structure to initialize.
 */
void mpipe_aud_buffer_pool_init(struct mpipe_buffer_pool *pool);

/**
 * @brief Give the block of an audio buffer to the slab a driver frees it to.
 *
 * A sink that queues a block to a driver which frees it itself, as
 * @c i2s_write() frees to its memory slab, calls this first. When the block
 * comes from @p slab, the pool lets go of it: releasing the buffer then frees
 * only its header, and the block is the caller's to queue, or to free to
 * @p slab if the driver refuses it. Otherwise nothing changes and the caller
 * copies the payload instead.
 *
 * @param buf Buffer whose block is given away.
 * @param slab Memory slab the driver frees the block to.
 *
 * @retval 0 The block belongs to @p slab and is now the caller's.
 * @retval -ENOTSUP The buffer is a view, has no pool, or its pool is not an
 *         audio buffer pool.
 * @retval -EXDEV The block comes from another slab.
 */
int mpipe_aud_buffer_pool_hand_over(struct net_buf *buf, const struct k_mem_slab *slab);

/** @} */

#endif /* ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_BUFFER_POOL_H_ */
