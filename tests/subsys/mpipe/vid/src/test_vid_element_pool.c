/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>
#include <zephyr/video/video.h>
#include <zephyr/ztest.h>

#include <zephyr/mpipe/mpipe_buffer.h>
#include <zephyr/mpipe/vid/mpipe_vid_convert.h>
#include <zephyr/mpipe/vid/mpipe_vid_overlay.h>

/*
 * The converter and the overlay each have an output pool of their own, with
 * its free buffers in a list. An element downstream can still hold one of
 * these buffers when the pool stops, a sink that keeps the frame on screen for
 * example. That buffer must not reach the list of a later run.
 */

#define POOL_BUF_SIZE 64U

enum {
	CONVERT_ID,
	OVERLAY_ID,
};

ZTEST_SUITE(test_vid_element_pool, NULL, NULL, NULL, NULL, NULL);

static void pool_start(struct mpipe_buffer_pool *pool, uint8_t count)
{
	const struct mpipe_buffer_pool_config req = {
		.size = POOL_BUF_SIZE,
		.align = sizeof(void *),
		.min_buffers = count,
	};

	zassert_ok(mpipe_buffer_pool_set_req_config(pool, &req));
	zassert_ok(mpipe_buffer_pool_start(pool));
}

/* Every video buffer is free when as many as the heap has slots can be allocated */
static void assert_no_video_buffer_is_left(void)
{
	struct video_buffer *vbufs[CONFIG_VIDEO_BUFFER_POOL_NUM_MAX];

	for (uint8_t i = 0; i < ARRAY_SIZE(vbufs); i++) {
		vbufs[i] = video_buffer_aligned_alloc(POOL_BUF_SIZE, sizeof(void *), K_NO_WAIT);
		zassert_not_null(vbufs[i], "video buffer %u is still allocated", i);
	}

	for (uint8_t i = 0; i < ARRAY_SIZE(vbufs); i++) {
		zassert_ok(video_buffer_release(vbufs[i]));
	}
}

/* The run has exactly its buffers: they can be taken, and the list is then empty */
static void assert_the_run_has(struct mpipe_buffer_pool *pool, struct k_fifo *free_fifo,
			       uint8_t count)
{
	struct net_buf *bufs[CONFIG_VIDEO_BUFFER_POOL_NUM_MAX] = {NULL};

	for (uint8_t i = 0; i < count; i++) {
		zassert_false(k_fifo_is_empty(free_fifo), "buffer %u of the run is missing", i);
		zassert_ok(pool->acquire_buffer(pool, &bufs[i]));
		zassert_not_null(bufs[i]);
	}

	zassert_true(k_fifo_is_empty(free_fifo), "the list holds a buffer that is not of the run");

	for (uint8_t i = 0; i < count; i++) {
		net_buf_unref(bufs[i]);
	}
}

/* A buffer released after the stop, as a sink does with the frame it showed */
static void released_after_the_stop(struct mpipe_buffer_pool *pool, struct k_fifo *free_fifo)
{
	struct net_buf *late = NULL;

	pool_start(pool, 2);
	zassert_ok(pool->acquire_buffer(pool, &late));
	zassert_not_null(late);
	zassert_ok(mpipe_buffer_pool_stop(pool));

	net_buf_unref(late);
	zassert_true(k_fifo_is_empty(free_fifo), "a buffer of the stopped run is in the list");
	assert_no_video_buffer_is_left();

	pool_start(pool, 2);
	assert_the_run_has(pool, free_fifo, 2);
	zassert_ok(mpipe_buffer_pool_stop(pool));

	assert_no_video_buffer_is_left();
}

/* A buffer handed out before a stop and released after the next start */
static void released_after_the_next_start(struct mpipe_buffer_pool *pool,
					  struct k_fifo *free_fifo)
{
	struct net_buf *late = NULL;

	pool_start(pool, 1);
	zassert_ok(pool->acquire_buffer(pool, &late));
	zassert_not_null(late);
	zassert_ok(mpipe_buffer_pool_stop(pool));

	pool_start(pool, 1);
	net_buf_unref(late);
	assert_the_run_has(pool, free_fifo, 1);
	zassert_ok(mpipe_buffer_pool_stop(pool));

	assert_no_video_buffer_is_left();
}

ZTEST(test_vid_element_pool, test_convert_buffer_released_after_the_stop)
{
	static struct mpipe_vid_convert conv;

	zassert_ok(mpipe_vid_convert_init(&conv, CONVERT_ID));
	released_after_the_stop(&conv.out_pool, &conv.free_fifo);
}

ZTEST(test_vid_element_pool, test_convert_buffer_released_after_the_next_start)
{
	static struct mpipe_vid_convert conv;

	zassert_ok(mpipe_vid_convert_init(&conv, CONVERT_ID));
	released_after_the_next_start(&conv.out_pool, &conv.free_fifo);
}

ZTEST(test_vid_element_pool, test_overlay_buffer_released_after_the_stop)
{
	static struct mpipe_vid_overlay overlay;

	zassert_ok(mpipe_vid_overlay_init(&overlay, OVERLAY_ID));
	released_after_the_stop(&overlay.out_pool, &overlay.free_fifo);
}

ZTEST(test_vid_element_pool, test_overlay_buffer_released_after_the_next_start)
{
	static struct mpipe_vid_overlay overlay;

	zassert_ok(mpipe_vid_overlay_init(&overlay, OVERLAY_ID));
	released_after_the_next_start(&overlay.out_pool, &overlay.free_fifo);
}
