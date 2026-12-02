/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/drivers/video.h>
#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>

#include <zephyr/mpipe/mpipe_buffer.h>
#include <zephyr/mpipe/vid/mpipe_vid_buffer_pool_client.h>

LOG_MODULE_REGISTER(mpipe_vid_buffer_pool_client, CONFIG_MPIPE_LOG_LEVEL);

/* Is this one of the video buffers the pool allocated when it last started? */
static bool mpipe_vid_buffer_pool_client_owns(const struct mpipe_vid_buffer_pool_client *zbpc,
					      const struct video_buffer *vbuf)
{
	for (uint8_t i = 0; i < zbpc->vbuf_count; i++) {
		if (zbpc->vbufs[i] == vbuf) {
			return true;
		}
	}

	return false;
}

/* Give the free video buffers back to the video buffer heap */
static void mpipe_vid_buffer_pool_client_free_list(struct mpipe_vid_buffer_pool_client *zbpc)
{
	struct video_buffer *vbuf;

	while ((vbuf = k_fifo_get(&zbpc->fifo, K_NO_WAIT)) != NULL) {
		(void)video_buffer_release(vbuf);
	}
}

static int mpipe_vid_buffer_pool_client_start(struct mpipe_buffer_pool *pool)
{
	struct mpipe_vid_buffer_pool_client *zbpc = (struct mpipe_vid_buffer_pool_client *)pool;
	k_spinlock_key_t key;

	if (pool->config.min_buffers > ARRAY_SIZE(zbpc->vbufs)) {
		LOG_ERR("min_buffers=%u exceeds CONFIG_VIDEO_BUFFER_POOL_NUM_MAX=%u",
			pool->config.min_buffers, CONFIG_VIDEO_BUFFER_POOL_NUM_MAX);
		return -EINVAL;
	}

	/* Whatever happened before, this run starts with its own buffers only */
	mpipe_vid_buffer_pool_client_free_list(zbpc);

	key = k_spin_lock(&zbpc->lock);
	zbpc->vbuf_count = 0;
	atomic_set(&zbpc->flushing, 0);
	k_spin_unlock(&zbpc->lock, key);

	for (uint8_t i = 0; i < pool->config.min_buffers; i++) {
		struct video_buffer *vbuf = video_buffer_aligned_alloc(
			pool->config.size, pool->config.align, K_NO_WAIT);

		if (vbuf == NULL) {
			LOG_ERR("Unable to alloc video buffer");
			key = k_spin_lock(&zbpc->lock);
			zbpc->vbuf_count = 0;
			k_spin_unlock(&zbpc->lock, key);
			mpipe_vid_buffer_pool_client_free_list(zbpc);
			return -ENOBUFS;
		}

		/* A buffer of an earlier run may come back while this one starts */
		key = k_spin_lock(&zbpc->lock);
		zbpc->vbufs[zbpc->vbuf_count++] = vbuf;
		k_spin_unlock(&zbpc->lock, key);

		k_fifo_put(&zbpc->fifo, vbuf);
	}

	LOG_INF("Started buffer pool");

	return 0;
}

static int mpipe_vid_buffer_pool_client_stop(struct mpipe_buffer_pool *pool)
{
	struct mpipe_vid_buffer_pool_client *zbpc = (struct mpipe_vid_buffer_pool_client *)pool;
	k_spinlock_key_t key;

	/*
	 * A buffer still in flight is released when it comes back, see the
	 * release hook. Under the lock: a release that has read the flag clear
	 * has put its buffer in the FIFO before the FIFO is emptied below.
	 */
	key = k_spin_lock(&zbpc->lock);
	atomic_set(&zbpc->flushing, 1);
	k_spin_unlock(&zbpc->lock, key);

	mpipe_vid_buffer_pool_client_free_list(zbpc);

	/* An acquire that waits for a buffer to come back gives up */
	k_fifo_cancel_wait(&zbpc->fifo);

	return 0;
}

static int mpipe_vid_buffer_pool_client_acquire_buffer(struct mpipe_buffer_pool *pool,
						       struct net_buf **buf)
{
	struct mpipe_vid_buffer_pool_client *zbpc = (struct mpipe_vid_buffer_pool_client *)pool;
	struct video_buffer *vbuf;
	struct net_buf *nb;
	struct mpipe_buffer_meta *m;

	__ASSERT_NO_MSG(buf != NULL);

	vbuf = k_fifo_get(&zbpc->fifo, K_FOREVER);
	if (vbuf == NULL) {
		/* The pool stopped while this call waited */
		return -EPIPE;
	}

	/*
	 * Wrap the video buffer payload into a net_buf from mpipe's pool. The
	 * net_buf is freed on its last unref and the payload comes back here.
	 */
	nb = net_buf_alloc_with_data(pool->nb_pool, vbuf->buffer, vbuf->size, K_NO_WAIT);
	if (nb == NULL) {
		k_fifo_put(&zbpc->fifo, vbuf);
		return -ENOBUFS;
	}

	m = mpipe_buffer_get_meta(nb);
	m->pool = pool;
	m->driver_buf = vbuf;
	m->bytes_used = vbuf->bytesused;
	m->pts = 0;
	nb->len = m->bytes_used;

	*buf = nb;

	return 0;
}

static int mpipe_vid_buffer_pool_client_release_buffer(struct mpipe_buffer_pool *pool,
						       struct net_buf *buf)
{
	struct mpipe_vid_buffer_pool_client *zbpc = (struct mpipe_vid_buffer_pool_client *)pool;
	struct mpipe_buffer_meta *m;
	struct video_buffer *vbuf;
	k_spinlock_key_t key;
	bool recycle;

	__ASSERT_NO_MSG(pool != NULL);
	__ASSERT_NO_MSG(buf != NULL);

	/* The net_buf is about to be freed: only the video buffer is recycled */
	m = mpipe_buffer_get_meta(buf);
	vbuf = (m != NULL) ? (struct video_buffer *)m->driver_buf : NULL;
	if (vbuf == NULL) {
		return -EINVAL;
	}

	/*
	 * A buffer goes back in the FIFO only while the run that allocated it
	 * lasts. The test and the put are one step for the stop, which sets the
	 * flag under the same lock and then empties the FIFO.
	 */
	key = k_spin_lock(&zbpc->lock);
	recycle = atomic_get(&zbpc->flushing) == 0 && mpipe_vid_buffer_pool_client_owns(zbpc, vbuf);
	if (recycle) {
		vbuf->bytesused = m->bytes_used;
		k_fifo_put(&zbpc->fifo, vbuf);
	}
	k_spin_unlock(&zbpc->lock, key);

	/* The pool stopped, or started again, while this buffer was in flight */
	if (!recycle) {
		return video_buffer_release(vbuf);
	}

	return 0;
}

void mpipe_vid_buffer_pool_client_init(struct mpipe_buffer_pool *pool)
{
	__ASSERT_NO_MSG(pool != NULL);

	struct mpipe_vid_buffer_pool_client *vbpc = (struct mpipe_vid_buffer_pool_client *)pool;

	k_fifo_init(&vbpc->fifo);

	mpipe_buffer_pool_init(pool);

	pool->start = mpipe_vid_buffer_pool_client_start;
	pool->stop = mpipe_vid_buffer_pool_client_stop;
	pool->acquire_buffer = mpipe_vid_buffer_pool_client_acquire_buffer;
	pool->release_buffer = mpipe_vid_buffer_pool_client_release_buffer;
}
