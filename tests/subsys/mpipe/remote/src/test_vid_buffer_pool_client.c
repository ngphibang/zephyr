/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/net_buf.h>
#include <zephyr/video/video.h>
#include <zephyr/ztest.h>

#include <zephyr/mpipe/mpipe_buffer.h>
#include <zephyr/mpipe/vid/mpipe_vid_buffer_pool_client.h>

/*
 * The pool of a client element across a stop and a start. An element can still
 * hold a buffer when the pool stops, and release it once the pool has started
 * again: that buffer has the size of the format before, and is not one of the
 * buffers of the new run.
 */

#define POOL_BUF_SIZE 64U

static struct mpipe_vid_buffer_pool_client client_pool;

static void client_pool_before(void *f)
{
	ARG_UNUSED(f);

	memset(&client_pool, 0, sizeof(client_pool));
	mpipe_vid_buffer_pool_client_init(&client_pool.pool);
}

ZTEST_SUITE(test_vid_buffer_pool_client, NULL, NULL, client_pool_before, NULL, NULL);

static void pool_start(uint8_t count)
{
	const struct mpipe_buffer_pool_config req = {
		.size = POOL_BUF_SIZE,
		.align = sizeof(void *),
		.min_buffers = count,
	};

	zassert_ok(mpipe_buffer_pool_set_req_config(&client_pool.pool, &req));
	zassert_ok(mpipe_buffer_pool_start(&client_pool.pool));
}

/* How many video buffers nobody has allocated */
static uint8_t free_video_buffers(void)
{
	struct video_buffer *vbufs[CONFIG_VIDEO_BUFFER_POOL_NUM_MAX];
	uint8_t count = 0;

	while (count < ARRAY_SIZE(vbufs)) {
		vbufs[count] = video_buffer_aligned_alloc(POOL_BUF_SIZE, sizeof(void *), K_NO_WAIT);
		if (vbufs[count] == NULL) {
			break;
		}
		count++;
	}

	for (uint8_t i = 0; i < count; i++) {
		zassert_ok(video_buffer_release(vbufs[i]));
	}

	return count;
}

/* A stop gives back every buffer the pool allocated */
ZTEST(test_vid_buffer_pool_client, test_a_stop_frees_the_buffers_of_the_pool)
{
	uint8_t free_before = free_video_buffers();

	pool_start(3);
	zassert_equal(free_video_buffers(), free_before - 3);

	zassert_ok(mpipe_buffer_pool_stop(&client_pool.pool));
	zassert_equal(free_video_buffers(), free_before);
}

/*
 * A buffer handed out before a stop and released after the next start is
 * freed. It must not be added to the buffers of the new run.
 */
ZTEST(test_vid_buffer_pool_client, test_a_buffer_of_the_last_run_is_freed_when_it_returns)
{
	struct mpipe_buffer_pool *pool = &client_pool.pool;
	uint8_t free_before = free_video_buffers();
	struct net_buf *late = NULL;

	pool_start(1);
	zassert_ok(pool->acquire_buffer(pool, &late));
	zassert_not_null(late);
	zassert_ok(mpipe_buffer_pool_stop(pool));

	pool_start(1);
	zassert_equal(free_video_buffers(), free_before - 2, "the held buffer and the new one");

	net_buf_unref(late);
	zassert_equal(free_video_buffers(), free_before - 1,
		      "the buffer of the last run joined the new one");

	zassert_ok(mpipe_buffer_pool_stop(pool));
	zassert_equal(free_video_buffers(), free_before);
}

/* A buffer released while the pool is stopped is freed at once */
ZTEST(test_vid_buffer_pool_client, test_a_buffer_released_after_the_stop_is_freed)
{
	struct mpipe_buffer_pool *pool = &client_pool.pool;
	uint8_t free_before = free_video_buffers();
	struct net_buf *late = NULL;

	pool_start(2);
	zassert_ok(pool->acquire_buffer(pool, &late));
	zassert_ok(mpipe_buffer_pool_stop(pool));
	zassert_equal(free_video_buffers(), free_before - 1, "only the held buffer is left");

	net_buf_unref(late);
	zassert_equal(free_video_buffers(), free_before);
}
