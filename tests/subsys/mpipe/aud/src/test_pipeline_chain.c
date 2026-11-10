/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * One served pipeline of several elements, as the remote of dmic_fft_i2s
 * runs it: app_src -> gain -> fft -> ifft -> gain -> app_sink behind one
 * pipeline server. The formats are set at both ends only, the elements in
 * between negotiate the spectrum between fft and ifft, and one block goes
 * through the whole chain.
 */

#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include <zephyr/mpipe/mpipe.h>
#include <zephyr/mpipe/base/mpipe_app_sink.h>
#include <zephyr/mpipe/base/mpipe_app_src.h>
#include <zephyr/mpipe/aud/mpipe_aud_fft.h>
#include <zephyr/mpipe/aud/mpipe_aud_gain.h>
#include <zephyr/mpipe/aud/mpipe_aud_pipeline_server.h>

enum {
	PIPE_ID,
	SRC_ID,
	IN_GAIN_ID,
	FFT_ID,
	IFFT_ID,
	OUT_GAIN_ID,
	SINK_ID,
};

/* 16 kHz, 32-bit stereo, 16 ms: 256 frames, the FFT length */
#define CHAIN_INTERVAL 16000U
#define CHAIN_FRAMES   256U
#define CHAIN_SAMPLES  (CHAIN_FRAMES * 2U)

/* What the round trip through the float transforms may move a sample by */
#define CHAIN_TOLERANCE 65536

struct test_aud_chain_fixture {
	struct mpipe pipeline;
	struct mpipe_app_src app_src;
	struct mpipe_aud_gain in_gain;
	struct mpipe_aud_fft fft;
	struct mpipe_aud_fft ifft;
	struct mpipe_aud_gain out_gain;
	struct mpipe_app_sink app_sink;
	struct mpipe_pipeline_server server;
};

static void *chain_setup(void)
{
	static struct test_aud_chain_fixture fixture;

	return &fixture;
}

static void chain_after(void *f)
{
	struct test_aud_chain_fixture *fix = f;

	(void)mpipe_element_set_state((struct mpipe_element *)&fix->pipeline, MPIPE_STATE_READY);
}

ZTEST_SUITE(test_aud_chain, NULL, chain_setup, NULL, chain_after, NULL);

static void chain_build(struct test_aud_chain_fixture *fix, int in_percent, int out_percent)
{
	memset(fix, 0, sizeof(*fix));

	zassert_ok(mpipe_pipeline_init(&fix->pipeline, PIPE_ID));
	zassert_ok(mpipe_app_src_init(&fix->app_src, SRC_ID));
	zassert_ok(mpipe_aud_gain_init(&fix->in_gain, IN_GAIN_ID));
	zassert_ok(mpipe_aud_fft_init(&fix->fft, FFT_ID));
	zassert_ok(mpipe_aud_ifft_init(&fix->ifft, IFFT_ID));
	zassert_ok(mpipe_aud_gain_init(&fix->out_gain, OUT_GAIN_ID));
	zassert_ok(mpipe_app_sink_init(&fix->app_sink, SINK_ID));
	zassert_ok(mpipe_object_set_properties((struct mpipe_object *)&fix->in_gain,
					       MPIPE_PROP_AUD_TRANSFORM_GAIN,
					       MPIPE_PROP_INT(in_percent),
					       MPIPE_PROP_LIST_END));
	zassert_ok(mpipe_object_set_properties((struct mpipe_object *)&fix->out_gain,
					       MPIPE_PROP_AUD_TRANSFORM_GAIN,
					       MPIPE_PROP_INT(out_percent),
					       MPIPE_PROP_LIST_END));

	zassert_ok(mpipe_bin_add((struct mpipe_bin *)&fix->pipeline,
				 (struct mpipe_element *)&fix->app_src,
				 (struct mpipe_element *)&fix->in_gain,
				 (struct mpipe_element *)&fix->fft,
				 (struct mpipe_element *)&fix->ifft,
				 (struct mpipe_element *)&fix->out_gain,
				 (struct mpipe_element *)&fix->app_sink, NULL));
	zassert_ok(mpipe_element_link((struct mpipe_element *)&fix->app_src,
				      (struct mpipe_element *)&fix->in_gain,
				      (struct mpipe_element *)&fix->fft,
				      (struct mpipe_element *)&fix->ifft,
				      (struct mpipe_element *)&fix->out_gain,
				      (struct mpipe_element *)&fix->app_sink, NULL));
	zassert_ok(mpipe_element_set_state((struct mpipe_element *)&fix->pipeline,
					   MPIPE_STATE_READY));
	zassert_ok(mpipe_pipeline_server_init(&fix->server, &fix->pipeline, &fix->app_src,
					      &fix->app_sink));
}

/* Both ends of the chain are PCM, though fft and ifft trade a spectrum in between */
ZTEST_F(test_aud_chain, test_chain_format_caps)
{
	struct audio_caps caps;

	chain_build(fixture, 100, 100);

	zassert_ok(mpipe_aud_pipeline_server_get_format_caps(&fixture->server, MPIPE_PAD_SINK, 0U,
							     &caps));
	zassert_equal(caps.format, AUDIO_FORMAT_PCM);
	zassert_not_equal(caps.supported_bit_widths & AUDIO_BIT_WIDTH_32, 0U);

	zassert_ok(mpipe_aud_pipeline_server_get_format_caps(&fixture->server, MPIPE_PAD_SRC, 0U,
							     &caps));
	zassert_equal(caps.format, AUDIO_FORMAT_PCM);
}

/*
 * A 200 % gain, the round trip and a 50 % gain give the input back, within
 * what the float transforms lose
 */
ZTEST_F(test_aud_chain, test_chain_process)
{
	static int32_t in[CHAIN_SAMPLES] __aligned(64);
	static int32_t ref[CHAIN_SAMPLES];
	static int32_t out[CHAIN_SAMPLES] __aligned(64);
	struct mpipe_aud_format in_fmt = {
		.direction = MPIPE_PAD_SINK,
		.format = AUDIO_FORMAT_PCM,
		.sample_rate = 16000U,
		.bit_width = 32U,
		.channels = 2U,
		.frame_interval = CHAIN_INTERVAL,
		.interleaved = true,
	};
	struct mpipe_aud_format out_fmt = in_fmt;
	uint32_t used = 0U;

	out_fmt.direction = MPIPE_PAD_SRC;

	chain_build(fixture, 200, 50);

	/* Left a ramp, right its opposite, well inside the range after the 200 % */
	for (uint32_t i = 0U; i < CHAIN_FRAMES; i++) {
		int32_t v = ((int32_t)i - (int32_t)(CHAIN_FRAMES / 2U)) * 100000;

		in[2U * i] = v;
		in[2U * i + 1U] = -v;
	}
	memcpy(ref, in, sizeof(ref));

	zassert_ok(mpipe_aud_pipeline_server_set_format(&fixture->server, &in_fmt));
	zassert_ok(mpipe_aud_pipeline_server_set_format(&fixture->server, &out_fmt));
	zassert_true(in_fmt.size >= sizeof(in), "Input block of %u bytes", in_fmt.size);
	zassert_true(out_fmt.size >= sizeof(out), "Output block of %u bytes", out_fmt.size);

	zassert_ok(mpipe_pipeline_server_set_state(&fixture->server, MPIPE_STATE_PLAYING));
	zassert_ok(mpipe_pipeline_server_process(&fixture->server, in, sizeof(in), out,
						 sizeof(out), &used));
	zassert_equal(used, sizeof(out), "%u bytes out", used);

	for (uint32_t i = 0U; i < CHAIN_SAMPLES; i++) {
		int32_t diff = out[i] - ref[i];

		zassert_true(abs(diff) <= CHAIN_TOLERANCE, "Sample %u: %d, expected %d", i, out[i],
			     ref[i]);
	}

	zassert_ok(mpipe_pipeline_server_eos(&fixture->server));
}

/* Each gain of the chain is its own element: setting one leaves the other */
ZTEST_F(test_aud_chain, test_chain_gains_apart)
{
	int in_percent = 0;
	int out_percent = 0;

	chain_build(fixture, 300, 25);

	zassert_ok(mpipe_object_get_properties((struct mpipe_object *)&fixture->in_gain,
					       MPIPE_PROP_AUD_TRANSFORM_GAIN, &in_percent,
					       MPIPE_PROP_LIST_END));
	zassert_ok(mpipe_object_get_properties((struct mpipe_object *)&fixture->out_gain,
					       MPIPE_PROP_AUD_TRANSFORM_GAIN, &out_percent,
					       MPIPE_PROP_LIST_END));
	zassert_equal(in_percent, 300);
	zassert_equal(out_percent, 25);
}
