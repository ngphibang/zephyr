/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/util.h>

#include <zephyr/mpipe/mpipe_buffer.h>
#include <zephyr/mpipe/aud/mpipe_aud_buffer_pool_client.h>

LOG_MODULE_REGISTER(mpipe_aud_buffer_pool_client, CONFIG_MPIPE_LOG_LEVEL);

#if defined(CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_ZEPHYR_REGION)
#define AUD_CLIENT_STORE_SECTION                                                                   \
	Z_GENERIC_SECTION(CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_ZEPHYR_REGION_NAME)
#else
#define AUD_CLIENT_STORE_SECTION __noinit_named(mpipe_aud_client_store)
#endif

#define AUD_CLIENT_ALIGN_MAX CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_ALIGN_MAX
#define AUD_CLIENT_POOL_SIZE                                                                       \
	ROUND_UP(CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_POOL_SIZE, AUD_CLIENT_ALIGN_MAX)

BUILD_ASSERT(IS_POWER_OF_TWO(AUD_CLIENT_ALIGN_MAX),
	     "MPIPE_AUD_BUFFER_POOL_CLIENT_ALIGN_MAX must be a power of two");

/*
 * One slice per client pool. Each slice starts on an AUD_CLIENT_ALIGN_MAX
 * boundary and holds the blocks of one memory slab.
 */
static uint8_t AUD_CLIENT_STORE_SECTION __aligned(AUD_CLIENT_ALIGN_MAX)
	aud_client_store[CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_POOL_COUNT][AUD_CLIENT_POOL_SIZE];

/* The pool each slice was given to, NULL while free */
static struct mpipe_aud_buffer_pool_client
	*aud_client_owners[CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_POOL_COUNT];

/* The slice a pool already has, or the next free one; NULL when none is left */
static uint8_t *mpipe_aud_buffer_pool_client_slice(struct mpipe_aud_buffer_pool_client *abpc)
{
	int free_slot = -1;

	for (int i = 0; i < CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_POOL_COUNT; i++) {
		if (aud_client_owners[i] == abpc) {
			return aud_client_store[i];
		}
		if (aud_client_owners[i] == NULL && free_slot < 0) {
			free_slot = i;
		}
	}

	if (free_slot < 0) {
		return NULL;
	}

	aud_client_owners[free_slot] = abpc;

	return aud_client_store[free_slot];
}

static int mpipe_aud_buffer_pool_client_start(struct mpipe_buffer_pool *pool)
{
	struct mpipe_aud_buffer_pool_client *abpc = (struct mpipe_aud_buffer_pool_client *)pool;
	uint32_t count = MAX(pool->config.min_buffers, 1U);
	size_t align = MAX(MAX(pool->config.align, 1U), sizeof(void *));
	size_t size;
	int ret;

	if (abpc->slice == NULL) {
		LOG_ERR("No slice: MPIPE_AUD_BUFFER_POOL_CLIENT_POOL_COUNT allows %d pools",
			CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_POOL_COUNT);
		return -ENOSPC;
	}

	if (pool->config.size == 0U) {
		LOG_ERR("No buffer size: the format is not set");
		return -EINVAL;
	}

	if (count > CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_NUM_MAX) {
		LOG_ERR("%u buffers needed, MPIPE_AUD_BUFFER_POOL_CLIENT_NUM_MAX allows %d", count,
			CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_NUM_MAX);
		return -ENOSPC;
	}

	/* Every block starts at slice + n * size: size must be a multiple of the alignment */
	if (!IS_POWER_OF_TWO(align) || align > AUD_CLIENT_ALIGN_MAX) {
		LOG_ERR("Alignment %zu not supported, MPIPE_AUD_BUFFER_POOL_CLIENT_ALIGN_MAX is %d",
			align, AUD_CLIENT_ALIGN_MAX);
		return -ENOTSUP;
	}

	/*
	 * Whole alignment units: the server maintains its cache on whole lines,
	 * and no other data may share a line with a buffer
	 */
	size = ROUND_UP(pool->config.size, align);

	if (size * count > AUD_CLIENT_POOL_SIZE) {
		LOG_ERR("%u buffers of %zu bytes do not fit in "
			"MPIPE_AUD_BUFFER_POOL_CLIENT_POOL_SIZE (%u)",
			count, size, (unsigned int)AUD_CLIENT_POOL_SIZE);
		return -ENOMEM;
	}

	/* A buffer of the previous run still in flight would be lost by a new slab */
	if (abpc->slab.buffer != NULL && k_mem_slab_num_used_get(&abpc->slab) != 0U) {
		LOG_ERR("%u buffers of the previous run are still in use",
			k_mem_slab_num_used_get(&abpc->slab));
		return -EBUSY;
	}

	ret = k_mem_slab_init(&abpc->slab, abpc->slice, size, count);
	if (ret != 0) {
		LOG_ERR("Unable to initialize the memory slab (%d)", ret);
		return ret;
	}

	pool->config.size = (uint32_t)size;
	pool->config.min_buffers = (uint8_t)count;

	return 0;
}

static int mpipe_aud_buffer_pool_client_set_config(struct mpipe_buffer_pool *pool,
						   const struct mpipe_buffer_pool_config *cfg)
{
	/* An alignment is a power of two: the larger of the two satisfies both */
	uint32_t align = MAX(MAX(pool->config.align, 1U), MAX(cfg->align, 1U));

	if (cfg->min_buffers > CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_NUM_MAX) {
		return -ENOSPC;
	}

	if (align > AUD_CLIENT_ALIGN_MAX) {
		return -ENOTSUP;
	}

	/* The size follows the format the owner set: only the count and alignment are negotiated */
	pool->config.min_buffers = MAX(cfg->min_buffers, pool->req_config.min_buffers);
	pool->config.align = (uint16_t)align;

	return 0;
}

static int mpipe_aud_buffer_pool_client_acquire_buffer(struct mpipe_buffer_pool *pool,
						       struct net_buf **buf)
{
	struct mpipe_aud_buffer_pool_client *abpc = (struct mpipe_aud_buffer_pool_client *)pool;
	struct mpipe_buffer_meta *m;
	struct net_buf *nb;
	void *block;

	__ASSERT_NO_MSG(buf != NULL);

	if (!pool->started || abpc->slab.buffer == NULL) {
		return -EPIPE;
	}

	if (k_mem_slab_alloc(&abpc->slab, &block, K_NO_WAIT) != 0) {
		return -ENOBUFS;
	}

	nb = net_buf_alloc_with_data(pool->nb_pool, block, pool->config.size, K_NO_WAIT);
	if (nb == NULL) {
		k_mem_slab_free(&abpc->slab, block);
		return -ENOBUFS;
	}

	m = mpipe_buffer_get_meta(nb);
	m->pool = pool;
	m->driver_buf = NULL;
	m->priv = NULL;
	m->parent = NULL;
	m->bytes_used = 0U;
	m->pts = 0U;
	nb->len = 0U;

	*buf = nb;

	return 0;
}

/* Runs before the buffer header is destroyed, while __buf still names the block */
static int mpipe_aud_buffer_pool_client_release_buffer(struct mpipe_buffer_pool *pool,
						       struct net_buf *buf)
{
	struct mpipe_aud_buffer_pool_client *abpc = (struct mpipe_aud_buffer_pool_client *)pool;

	if (buf->__buf == NULL || abpc->slab.buffer == NULL) {
		return -EINVAL;
	}

	/* Also after a stop: the block goes back to the slab the next start reuses */
	k_mem_slab_free(&abpc->slab, buf->__buf);

	return 0;
}

void mpipe_aud_buffer_pool_client_init(struct mpipe_buffer_pool *pool)
{
	__ASSERT_NO_MSG(pool != NULL);

	struct mpipe_aud_buffer_pool_client *abpc = (struct mpipe_aud_buffer_pool_client *)pool;

	/* A pool initialized again keeps its slice; start() fails when none was left */
	abpc->slice = mpipe_aud_buffer_pool_client_slice(abpc);
	abpc->slab.buffer = NULL;

	mpipe_buffer_pool_init(pool);

	pool->set_config = mpipe_aud_buffer_pool_client_set_config;
	pool->start = mpipe_aud_buffer_pool_client_start;
	pool->acquire_buffer = mpipe_aud_buffer_pool_client_acquire_buffer;
	pool->release_buffer = mpipe_aud_buffer_pool_client_release_buffer;
}
