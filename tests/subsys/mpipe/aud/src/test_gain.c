/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The gain element scales 32-bit PCM by a Q16.16 gain, clamped to the
 * 32-bit range: x = clamp((x * G) >> 16). A library backend may round the
 * product its own way, by a few LSB.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/ztest.h>
#include <zephyr/zbus/zbus.h>

#include <zephyr/mpipe/mpipe.h>
#include <zephyr/mpipe/base/mpipe_app_sink.h>
#include <zephyr/mpipe/base/mpipe_app_src.h>
#include <zephyr/mpipe/aud/mpipe_aud_gain.h>

ZBUS_MSG_SUBSCRIBER_DEFINE(test_gain_sub);

enum {
	PIPE_ID,
	SRC_ID,
	GAIN_ID,
	SINK_ID,
};

/* 16 kHz, 32-bit stereo, 4 ms: blocks of 64 frames */
#define GAIN_RATE     16000U
#define GAIN_INTERVAL 4000U
#define GAIN_SAMPLES  128U

/*
 * Largest difference from (x * G) >> 16: 0 in plain C, 2^(e + 1) for a
 * library that rounds, e being 3 at most for gains up to 1000%.
 */
#define GAIN_TOLERANCE (IS_ENABLED(CONFIG_MPIPE_AUD_DSP_LIBRARY_ADHOC) ? 0 : 16)

static int32_t test_in[GAIN_SAMPLES];

static struct {
	atomic_t count;
	uint32_t bytes;
	int32_t data[GAIN_SAMPLES];
} gain_out;

static void test_gain_cb(const struct net_buf *buf, void *user_data)
{
	uint32_t bytes = mpipe_buffer_get_meta(buf)->bytes_used;

	ARG_UNUSED(user_data);

	gain_out.bytes = bytes;
	memcpy(gain_out.data, buf->data, MIN(bytes, sizeof(gain_out.data)));
	atomic_inc(&gain_out.count);
}

struct test_aud_gain_fixture {
	struct mpipe pipeline;
	struct mpipe_app_src app_src;
	struct mpipe_aud_gain gain;
	struct mpipe_app_sink app_sink;
	struct zbus_channel *bus;
};

static void *gain_suite_setup(void)
{
	static struct test_aud_gain_fixture fixture;

	/* Full scale both ways, zero, and steps in between */
	for (uint32_t i = 0U; i < GAIN_SAMPLES; i++) {
		int64_t step = (int64_t)(UINT32_MAX / GAIN_SAMPLES);

		test_in[i] = (int32_t)((int64_t)INT32_MIN + (int64_t)i * step);
	}
	test_in[0] = INT32_MIN;
	test_in[1] = INT32_MAX;
	test_in[2] = 0;
	test_in[3] = 1;
	test_in[4] = -1;

	return &fixture;
}

static void gain_after(void *f)
{
	struct test_aud_gain_fixture *fix = f;
	const struct zbus_channel *chan;
	struct mpipe_message msg;

	(void)mpipe_element_set_state((struct mpipe_element *)&fix->pipeline, MPIPE_STATE_READY);
	if (fix->bus != NULL) {
		(void)zbus_chan_rm_obs(fix->bus, &test_gain_sub, K_FOREVER);
	}

	while (zbus_sub_wait_msg(&test_gain_sub, &chan, &msg, K_NO_WAIT) == 0) {
	}
}

ZTEST_SUITE(test_aud_gain, NULL, gain_suite_setup, NULL, gain_after, NULL);

/* app_src -> gain(percent) -> app_sink, one block, and compare with (x * G) >> 16 */
static void gain_run(struct test_aud_gain_fixture *fix, int percent)
{
	static const struct mpipe_app_sink_cb cb = {
		.fn = test_gain_cb,
		.user_data = NULL,
	};
	int64_t g = ((int64_t)percent << 16) / 100;
	const struct zbus_channel *chan;
	struct mpipe_structure caps;
	struct mpipe_message msg;

	memset(fix, 0, sizeof(*fix));
	memset(&gain_out, 0, sizeof(gain_out));

	zassert_ok(mpipe_pipeline_init(&fix->pipeline, PIPE_ID));
	zassert_ok(mpipe_app_src_init(&fix->app_src, SRC_ID));
	zassert_ok(mpipe_aud_gain_init(&fix->gain, GAIN_ID));
	zassert_ok(mpipe_app_sink_init(&fix->app_sink, SINK_ID));

	zassert_ok(mpipe_structure_init_fields(
		&caps, MPIPE_MEDIA_AUDIO_PCM, MPIPE_CAPS_SAMPLE_RATE, MPIPE_TYPE_UINT, GAIN_RATE,
		MPIPE_CAPS_BIT_WIDTH, MPIPE_TYPE_UINT, 32U, MPIPE_CAPS_NUM_CHANNELS,
		MPIPE_TYPE_UINT, 2U, MPIPE_CAPS_INTERLEAVED, MPIPE_TYPE_BOOLEAN, true,
		MPIPE_CAPS_FRAME_INTERVAL, MPIPE_TYPE_UINT, GAIN_INTERVAL, MPIPE_CAPS_END));
	zassert_ok(mpipe_object_set_properties((struct mpipe_object *)&fix->app_src,
					       MPIPE_PROP_BASE_APP_SRC_CAPS, &caps,
					       MPIPE_PROP_LIST_END));
	zassert_ok(mpipe_object_set_properties((struct mpipe_object *)&fix->gain,
					       MPIPE_PROP_AUD_TRANSFORM_GAIN,
					       MPIPE_PROP_INT(percent),
					       MPIPE_PROP_LIST_END));
	zassert_ok(mpipe_object_set_properties((struct mpipe_object *)&fix->app_sink,
					       MPIPE_PROP_BASE_APP_SINK_CB, &cb,
					       MPIPE_PROP_LIST_END));

	zassert_ok(mpipe_bin_add((struct mpipe_bin *)&fix->pipeline,
				 (struct mpipe_element *)&fix->app_src,
				 (struct mpipe_element *)&fix->gain,
				 (struct mpipe_element *)&fix->app_sink, NULL));
	zassert_ok(mpipe_element_link((struct mpipe_element *)&fix->app_src,
				      (struct mpipe_element *)&fix->gain,
				      (struct mpipe_element *)&fix->app_sink, NULL));

	fix->bus = mpipe_element_get_bus_chan((struct mpipe_element *)&fix->pipeline);
	zassert_ok(zbus_chan_add_obs(fix->bus, &test_gain_sub, K_FOREVER));

	zassert_ok(mpipe_element_set_state((struct mpipe_element *)&fix->pipeline,
					   MPIPE_STATE_PLAYING));
	zassert_ok(mpipe_app_src_push(&fix->app_src, test_in, sizeof(test_in), K_SECONDS(1)));
	zassert_ok(mpipe_app_src_eos(&fix->app_src, K_SECONDS(1)));
	zassert_ok(zbus_sub_wait_msg(&test_gain_sub, &chan, &msg, K_SECONDS(5)));
	zassert_equal(msg.type, MPIPE_MESSAGE_EOS, "Expected EOS, got %d", msg.type);
	zassert_equal(atomic_get(&gain_out.count), 1, "Expected one block");
	zassert_equal(gain_out.bytes, sizeof(test_in), "Block of %u bytes", gain_out.bytes);

	for (uint32_t i = 0U; i < GAIN_SAMPLES; i++) {
		int64_t ref = ((int64_t)test_in[i] * g) >> 16;

		ref = CLAMP(ref, INT32_MIN, INT32_MAX);
		zassert_within((int64_t)gain_out.data[i], ref, GAIN_TOLERANCE,
			       "%d%%, sample %u: %d, expected %d", percent, i, gain_out.data[i],
			       (int32_t)ref);
	}

	/* Give the streaming thread back: the next run builds a new pipeline */
	zassert_ok(mpipe_element_set_state((struct mpipe_element *)&fix->pipeline,
					   MPIPE_STATE_READY));
	zassert_ok(zbus_chan_rm_obs(fix->bus, &test_gain_sub, K_FOREVER));
	fix->bus = NULL;
}

/* Below unity: a Q31 factor alone */
ZTEST_F(test_aud_gain, test_gain_attenuate)
{
	gain_run(fixture, 50);
	gain_run(fixture, 37);
}

/* Above unity, not a power of two: a factor and a shift, saturated */
ZTEST_F(test_aud_gain, test_gain_amplify)
{
	gain_run(fixture, 250);
	gain_run(fixture, 1000);
}

/* A power of two: a shift alone, saturated */
ZTEST_F(test_aud_gain, test_gain_power_of_two)
{
	gain_run(fixture, 200);
	gain_run(fixture, 400);
}

/* Zero mutes the block */
ZTEST_F(test_aud_gain, test_gain_mute)
{
	gain_run(fixture, 0);
}
