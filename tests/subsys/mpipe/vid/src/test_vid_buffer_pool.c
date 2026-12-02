/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/device.h>
#include <zephyr/net_buf.h>
#include <zephyr/video/video.h>
#include <zephyr/ztest.h>

#include <zephyr/mpipe/mpipe_buffer.h>
#include <zephyr/mpipe/vid/mpipe_vid_buffer_pool.h>
#include <zephyr/mpipe/vid/mpipe_vid_object.h>

/*
 * The input pool of a video element across a stop and a start: the pool keeps
 * its free buffers in a list, and a buffer can still be held by an element
 * when the pool stops. Neither may reach the next run.
 */

#define POOL_BUF_SIZE 64U

struct test_vid_buffer_pool_fixture {
	struct mpipe_vid_object vid_obj;
};

static void *vid_buffer_pool_suite_setup(void)
{
	static struct test_vid_buffer_pool_fixture fixture;

	return &fixture;
}

static void vid_buffer_pool_before(void *f)
{
	struct test_vid_buffer_pool_fixture *fix = f;

	memset(fix, 0, sizeof(*fix));

	/* An input pool only uses the video buffer heap: the device is not called */
	fix->vid_obj.vdev = DEVICE_DT_GET(DT_CHOSEN(zephyr_camera));
	fix->vid_obj.type = VIDEO_BUF_TYPE_INPUT;
	mpipe_vid_buffer_pool_init(&fix->vid_obj.pool.pool, &fix->vid_obj);
}

ZTEST_SUITE(test_vid_buffer_pool, NULL, vid_buffer_pool_suite_setup, vid_buffer_pool_before, NULL,
	    NULL);

static void pool_start(struct mpipe_vid_object *vid_obj, uint8_t count)
{
	const struct mpipe_buffer_pool_config req = {
		.size = POOL_BUF_SIZE,
		.align = sizeof(void *),
		.min_buffers = count,
	};

	zassert_ok(mpipe_buffer_pool_set_req_config(&vid_obj->pool.pool, &req));
	zassert_ok(mpipe_buffer_pool_start(&vid_obj->pool.pool));

	/* The pool stamps a buffer whose driver gave it a time: these have none */
	for (uint8_t i = 0; i < count; i++) {
		vid_obj->pool.vbufs[i]->timestamp = 0;
	}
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

/*
 * A stop frees the buffers of the pool, so it must also take them out of the
 * list of free ones. Otherwise the next run hands out what the list still
 * names, here a buffer that somebody else has allocated in the meantime.
 */
ZTEST_F(test_vid_buffer_pool, test_a_stop_empties_the_list_of_free_buffers)
{
	struct mpipe_buffer_pool *pool = &fixture->vid_obj.pool.pool;
	struct video_buffer *other;
	struct net_buf *buf = NULL;

	pool_start(&fixture->vid_obj, 2);
	zassert_ok(mpipe_buffer_pool_stop(pool));

	other = video_buffer_aligned_alloc(POOL_BUF_SIZE, sizeof(void *), K_NO_WAIT);
	zassert_not_null(other);

	pool_start(&fixture->vid_obj, 1);
	zassert_ok(pool->acquire_buffer(pool, &buf));
	zassert_not_null(buf);
	zassert_true(buf->data != other->buffer, "the pool gave a buffer that is not its own");

	net_buf_unref(buf);
	zassert_ok(mpipe_buffer_pool_stop(pool));
	zassert_ok(video_buffer_release(other));
	assert_no_video_buffer_is_left();
}

/*
 * A buffer handed out before a stop and released after the next start is not
 * one of the buffers of that run: it is freed, not added to them.
 */
ZTEST_F(test_vid_buffer_pool, test_a_buffer_of_the_last_run_is_freed_when_it_returns)
{
	struct mpipe_buffer_pool *pool = &fixture->vid_obj.pool.pool;
	struct net_buf *late = NULL;

	pool_start(&fixture->vid_obj, 1);
	zassert_ok(pool->acquire_buffer(pool, &late));
	zassert_not_null(late);
	zassert_ok(mpipe_buffer_pool_stop(pool));

	pool_start(&fixture->vid_obj, 1);
	net_buf_unref(late);
	zassert_ok(mpipe_buffer_pool_stop(pool));

	assert_no_video_buffer_is_left();
}
