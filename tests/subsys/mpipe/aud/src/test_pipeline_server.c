/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The audio adapter of the pipeline server, called as a transport binding
 * would: app_src -> gain -> app_sink served, its capabilities read as
 * struct audio_caps, the formats set on both sides and one block processed.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include <zephyr/mpipe/mpipe.h>
#include <zephyr/mpipe/base/mpipe_app_sink.h>
#include <zephyr/mpipe/base/mpipe_app_src.h>
#include <zephyr/mpipe/aud/mpipe_aud_gain.h>
#include <zephyr/mpipe/aud/mpipe_aud_pipeline_server.h>

enum {
	PIPE_ID,
	SRC_ID,
	GAIN_ID,
	SINK_ID,
};

/* 16 kHz, 32-bit stereo, 4 ms: 64 frames */
#define SRV_INTERVAL 4000U
#define SRV_SAMPLES  128U

struct test_aud_server_fixture {
	struct mpipe pipeline;
	struct mpipe_app_src app_src;
	struct mpipe_aud_gain gain;
	struct mpipe_app_sink app_sink;
	struct mpipe_pipeline_server server;
};

static void *server_setup(void)
{
	static struct test_aud_server_fixture fixture;

	return &fixture;
}

static void server_after(void *f)
{
	struct test_aud_server_fixture *fix = f;

	(void)mpipe_element_set_state((struct mpipe_element *)&fix->pipeline, MPIPE_STATE_READY);
}

ZTEST_SUITE(test_aud_server, NULL, server_setup, NULL, server_after, NULL);

static void server_build(struct test_aud_server_fixture *fix, int percent)
{
	memset(fix, 0, sizeof(*fix));

	zassert_ok(mpipe_pipeline_init(&fix->pipeline, PIPE_ID));
	zassert_ok(mpipe_app_src_init(&fix->app_src, SRC_ID));
	zassert_ok(mpipe_aud_gain_init(&fix->gain, GAIN_ID));
	zassert_ok(mpipe_app_sink_init(&fix->app_sink, SINK_ID));
	zassert_ok(mpipe_object_set_properties((struct mpipe_object *)&fix->gain,
					       MPIPE_PROP_AUD_TRANSFORM_GAIN,
					       MPIPE_PROP_INT(percent),
					       MPIPE_PROP_LIST_END));

	zassert_ok(mpipe_bin_add((struct mpipe_bin *)&fix->pipeline,
				 (struct mpipe_element *)&fix->app_src,
				 (struct mpipe_element *)&fix->gain,
				 (struct mpipe_element *)&fix->app_sink, NULL));
	zassert_ok(mpipe_element_link((struct mpipe_element *)&fix->app_src,
				      (struct mpipe_element *)&fix->gain,
				      (struct mpipe_element *)&fix->app_sink, NULL));
	zassert_ok(mpipe_element_set_state((struct mpipe_element *)&fix->pipeline,
					   MPIPE_STATE_READY));
	zassert_ok(mpipe_pipeline_server_init(&fix->server, &fix->pipeline, &fix->app_src,
					      &fix->app_sink));
}

/* The entry of the gain pipeline is PCM, and the format caps say so */
ZTEST_F(test_aud_server, test_server_format_caps)
{
	struct audio_caps caps;
	uint16_t align = 0U;
	uint8_t min_buffers = 0U;

	server_build(fixture, 100);

	zassert_ok(mpipe_aud_pipeline_server_get_format_caps(&fixture->server, MPIPE_PAD_SINK, 0U,
							     &caps));
	zassert_equal(caps.format, AUDIO_FORMAT_PCM);
	zassert_not_equal(caps.supported_sample_rates & AUDIO_SAMPLE_RATE_16000, 0U);
	zassert_not_equal(caps.supported_bit_widths & AUDIO_BIT_WIDTH_32, 0U);

	zassert_ok(mpipe_aud_pipeline_server_get_buf_caps(&fixture->server, MPIPE_PAD_SINK,
							  &min_buffers, &align));
	zassert_true(min_buffers >= 1U);
	zassert_true(align >= 1U);
}

/* Both formats set, one block through the gain, the result in the caller's memory */
ZTEST_F(test_aud_server, test_server_process)
{
	static int32_t in[SRV_SAMPLES] __aligned(64);
	static int32_t out[SRV_SAMPLES] __aligned(64);
	struct mpipe_aud_format in_fmt = {
		.direction = MPIPE_PAD_SINK,
		.format = AUDIO_FORMAT_PCM,
		.sample_rate = 16000U,
		.bit_width = 32U,
		.channels = 2U,
		.frame_interval = SRV_INTERVAL,
		.interleaved = true,
	};
	struct mpipe_aud_format out_fmt = in_fmt;
	uint32_t used = 0U;

	out_fmt.direction = MPIPE_PAD_SRC;

	server_build(fixture, 50);

	for (uint32_t i = 0U; i < SRV_SAMPLES; i++) {
		in[i] = (int32_t)(i * 1000U) - 64000;
	}

	zassert_ok(mpipe_aud_pipeline_server_set_format(&fixture->server, &in_fmt));
	zassert_ok(mpipe_aud_pipeline_server_set_format(&fixture->server, &out_fmt));
	zassert_true(in_fmt.size >= sizeof(in), "Input block of %u bytes", in_fmt.size);
	zassert_true(out_fmt.size >= sizeof(out), "Output block of %u bytes", out_fmt.size);

	zassert_ok(mpipe_pipeline_server_set_state(&fixture->server, MPIPE_STATE_PLAYING));
	zassert_ok(mpipe_pipeline_server_process(&fixture->server, in, sizeof(in), out,
						 sizeof(out), &used));
	zassert_equal(used, sizeof(out), "%u bytes out", used);

	/* The gain works in place: the input holds the result too */
	for (uint32_t i = 0U; i < SRV_SAMPLES; i++) {
		int32_t ref = ((int32_t)(i * 1000U) - 64000) / 2;

		zassert_equal(out[i], ref, "Sample %u: %d, expected %d", i, out[i], ref);
	}

	zassert_ok(mpipe_pipeline_server_eos(&fixture->server));
}

/* A format without a sample rate is refused */
ZTEST_F(test_aud_server, test_server_format_invalid)
{
	struct mpipe_aud_format sink_fmt = {
		.direction = MPIPE_PAD_SINK,
		.format = AUDIO_FORMAT_PCM,
		.sample_rate = 0U,
		.bit_width = 32U,
		.channels = 2U,
		.frame_interval = SRV_INTERVAL,
		.interleaved = true,
	};

	server_build(fixture, 100);

	zassert_equal(mpipe_aud_pipeline_server_set_format(&fixture->server, &sink_fmt), -EINVAL);
}
