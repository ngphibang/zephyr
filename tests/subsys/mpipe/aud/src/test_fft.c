/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The fft element turns each channel of a block of 32-bit PCM into its
 * spectrum and the ifft element turns the spectra back into stereo PCM. A
 * tone must land in its bin, and fft then ifft must give the block back.
 */

#include <math.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/ztest.h>
#include <zephyr/zbus/zbus.h>

#include <zephyr/mpipe/mpipe.h>
#include <zephyr/mpipe/base/mpipe_app_sink.h>
#include <zephyr/mpipe/base/mpipe_app_src.h>
#include <zephyr/mpipe/aud/mpipe_aud_fft.h>

ZBUS_MSG_SUBSCRIBER_DEFINE(test_fft_sub);

enum {
	PIPE_ID,
	SRC_ID,
	FFT_ID,
	IFFT_ID,
	SINK_ID,
};

/* 16 kHz, 16 ms: blocks of 256 samples per channel */
#define FFT_RATE     16000U
#define FFT_INTERVAL 16000U
#define FFT_N        256U
#define FFT_BINS     (FFT_N / 2U + 1U)
#define FFT_BLOCKS   4

/* The tones of the left and the right channel, in bins */
#define FFT_LEFT_BIN  8U
#define FFT_RIGHT_BIN 20U

/* Largest error of a sample after the round trip, in 32-bit LSB (about -90 dBFS) */
#define FFT_PCM_TOLERANCE 65536

static int32_t test_pcm[FFT_N * 2U];

static struct {
	atomic_t count;
	uint32_t bytes;
	uint8_t data[FFT_BINS * 2U * sizeof(float) * 2U];
} out_state;

static void test_out_cb(const struct net_buf *buf, void *user_data)
{
	uint32_t bytes = mpipe_buffer_get_meta(buf)->bytes_used;

	ARG_UNUSED(user_data);

	out_state.bytes = bytes;
	memcpy(out_state.data, buf->data, MIN(bytes, sizeof(out_state.data)));
	atomic_inc(&out_state.count);
}

struct test_aud_fft_fixture {
	struct mpipe pipeline;
	struct mpipe_app_src app_src;
	struct mpipe_aud_fft fft;
	struct mpipe_aud_fft ifft;
	struct mpipe_app_sink app_sink;
	struct zbus_channel *bus;
};

static void *fft_suite_setup(void)
{
	static struct test_aud_fft_fixture fixture;

	return &fixture;
}

/* A tone of amplitude amp (of full scale) at bin k, on every stride-th sample from pcm */
static void fft_tone(int32_t *pcm, uint32_t stride, uint32_t k, float amp)
{
	for (uint32_t i = 0U; i < FFT_N; i++) {
		float phase = 2.0f * 3.14159265f * (float)(k * i) / (float)FFT_N;

		pcm[i * stride] = (int32_t)(amp * cosf(phase) * 2147483648.0f);
	}
}

/* app_src(32-bit PCM of channels channels) -> fft [-> ifft] -> app_sink */
static void fft_pipeline_build(struct test_aud_fft_fixture *fix, uint32_t channels, bool round_trip)
{
	static const struct mpipe_app_sink_cb cb = {
		.fn = test_out_cb,
		.user_data = NULL,
	};
	struct mpipe_structure caps;

	memset(fix, 0, sizeof(*fix));
	memset(&out_state, 0, sizeof(out_state));

	zassert_ok(mpipe_pipeline_init(&fix->pipeline, PIPE_ID));
	zassert_ok(mpipe_app_src_init(&fix->app_src, SRC_ID));
	zassert_ok(mpipe_aud_fft_init(&fix->fft, FFT_ID));
	zassert_ok(mpipe_aud_ifft_init(&fix->ifft, IFFT_ID));
	zassert_ok(mpipe_app_sink_init(&fix->app_sink, SINK_ID));

	zassert_ok(mpipe_structure_init_fields(
		&caps, MPIPE_MEDIA_AUDIO_PCM, MPIPE_CAPS_SAMPLE_RATE, MPIPE_TYPE_UINT, FFT_RATE,
		MPIPE_CAPS_BIT_WIDTH, MPIPE_TYPE_UINT, 32U, MPIPE_CAPS_NUM_CHANNELS,
		MPIPE_TYPE_UINT, channels, MPIPE_CAPS_INTERLEAVED, MPIPE_TYPE_BOOLEAN, true,
		MPIPE_CAPS_FRAME_INTERVAL, MPIPE_TYPE_UINT, FFT_INTERVAL, MPIPE_CAPS_END));
	zassert_ok(mpipe_object_set_properties((struct mpipe_object *)&fix->app_src,
					       MPIPE_PROP_BASE_APP_SRC_CAPS, &caps,
					       MPIPE_PROP_LIST_END));
	zassert_ok(mpipe_object_set_properties((struct mpipe_object *)&fix->app_sink,
					       MPIPE_PROP_BASE_APP_SINK_CB, &cb,
					       MPIPE_PROP_LIST_END));

	if (round_trip) {
		zassert_ok(mpipe_bin_add((struct mpipe_bin *)&fix->pipeline,
					 (struct mpipe_element *)&fix->app_src,
					 (struct mpipe_element *)&fix->fft,
					 (struct mpipe_element *)&fix->ifft,
					 (struct mpipe_element *)&fix->app_sink, NULL));
		zassert_ok(mpipe_element_link((struct mpipe_element *)&fix->app_src,
					      (struct mpipe_element *)&fix->fft,
					      (struct mpipe_element *)&fix->ifft,
					      (struct mpipe_element *)&fix->app_sink, NULL));
	} else {
		zassert_ok(mpipe_bin_add((struct mpipe_bin *)&fix->pipeline,
					 (struct mpipe_element *)&fix->app_src,
					 (struct mpipe_element *)&fix->fft,
					 (struct mpipe_element *)&fix->app_sink, NULL));
		zassert_ok(mpipe_element_link((struct mpipe_element *)&fix->app_src,
					      (struct mpipe_element *)&fix->fft,
					      (struct mpipe_element *)&fix->app_sink, NULL));
	}

	fix->bus = mpipe_element_get_bus_chan((struct mpipe_element *)&fix->pipeline);
	zassert_ok(zbus_chan_add_obs(fix->bus, &test_fft_sub, K_FOREVER));
}

/* Push FFT_BLOCKS blocks of test_pcm and EOS, and wait for the EOS */
static void fft_pipeline_stream(struct test_aud_fft_fixture *fix, uint32_t channels)
{
	uint32_t size = FFT_N * sizeof(int32_t) * channels;
	const struct zbus_channel *chan;
	struct mpipe_message msg;

	zassert_ok(mpipe_element_set_state((struct mpipe_element *)&fix->pipeline,
					   MPIPE_STATE_PLAYING));

	for (int i = 0; i < FFT_BLOCKS; i++) {
		zassert_ok(mpipe_app_src_push(&fix->app_src, test_pcm, size, K_SECONDS(1)),
			   "Failed to push block %d", i);
	}

	zassert_ok(mpipe_app_src_eos(&fix->app_src, K_SECONDS(1)));
	zassert_ok(zbus_sub_wait_msg(&test_fft_sub, &chan, &msg, K_SECONDS(5)),
		   "No pipeline message");
	zassert_equal(msg.type, MPIPE_MESSAGE_EOS, "Expected EOS, got %d", msg.type);
	zassert_equal(atomic_get(&out_state.count), FFT_BLOCKS, "Expected %d blocks, got %ld",
		      FFT_BLOCKS, atomic_get(&out_state.count));
}

static void fft_after(void *f)
{
	struct test_aud_fft_fixture *fix = f;
	const struct zbus_channel *chan;
	struct mpipe_message msg;

	(void)mpipe_element_set_state((struct mpipe_element *)&fix->pipeline, MPIPE_STATE_READY);
	if (fix->bus != NULL) {
		(void)zbus_chan_rm_obs(fix->bus, &test_fft_sub, K_FOREVER);
	}

	/* A test that fails negotiation leaves its error message for the next one */
	while (zbus_sub_wait_msg(&test_fft_sub, &chan, &msg, K_NO_WAIT) == 0) {
	}
}

ZTEST_SUITE(test_aud_fft, NULL, fft_suite_setup, NULL, fft_after, NULL);

/* A mono tone at bin 8 gives one bin of magnitude amp * n / 2, the others near 0 */
ZTEST_F(test_aud_fft, test_fft_tone_bin)
{
	const float amp = 0.5f;
	const float *bins = (const float *)(const void *)out_state.data;

	fft_tone(test_pcm, 1U, FFT_LEFT_BIN, amp);
	fft_pipeline_build(fixture, 1U, false);
	fft_pipeline_stream(fixture, 1U);

	zassert_equal(out_state.bytes, FFT_BINS * 2U * sizeof(float), "Spectrum of %u bytes",
		      out_state.bytes);

	for (uint32_t k = 0U; k < FFT_BINS; k++) {
		float mag = sqrtf(bins[2U * k] * bins[2U * k] +
				  bins[2U * k + 1U] * bins[2U * k + 1U]);
		float expected = (k == FFT_LEFT_BIN) ? amp * (float)FFT_N / 2.0f : 0.0f;

		zassert_within(mag, expected, 0.01f, "Bin %u: magnitude %d/1000, expected %d/1000",
			       k, (int)(mag * 1000.0f), (int)(expected * 1000.0f));
	}
}

/* Stereo through fft then ifft comes back as it went in */
ZTEST_F(test_aud_fft, test_fft_ifft_round_trip_stereo)
{
	const int32_t *pcm = (const int32_t *)(const void *)out_state.data;

	fft_tone(&test_pcm[0], 2U, FFT_LEFT_BIN, 0.25f);
	fft_tone(&test_pcm[1], 2U, FFT_RIGHT_BIN, 0.5f);
	fft_pipeline_build(fixture, 2U, true);
	fft_pipeline_stream(fixture, 2U);

	zassert_equal(out_state.bytes, FFT_N * 2U * sizeof(int32_t), "Block of %u bytes",
		      out_state.bytes);

	for (uint32_t i = 0U; i < FFT_N * 2U; i++) {
		zassert_within(pcm[i], test_pcm[i], FFT_PCM_TOLERANCE,
			       "Sample %u: %d, expected %d", i, pcm[i], test_pcm[i]);
	}
}

/* Mono through fft then ifft comes back on both sides of a stereo block */
ZTEST_F(test_aud_fft, test_fft_ifft_round_trip_mono)
{
	const int32_t *pcm = (const int32_t *)(const void *)out_state.data;

	fft_tone(test_pcm, 1U, FFT_RIGHT_BIN, 0.5f);
	fft_pipeline_build(fixture, 1U, true);
	fft_pipeline_stream(fixture, 1U);

	zassert_equal(out_state.bytes, FFT_N * 2U * sizeof(int32_t), "Block of %u bytes",
		      out_state.bytes);

	for (uint32_t i = 0U; i < FFT_N; i++) {
		zassert_within(pcm[2U * i], test_pcm[i], FFT_PCM_TOLERANCE,
			       "Left sample %u: %d, expected %d", i, pcm[2U * i], test_pcm[i]);
		zassert_equal(pcm[2U * i + 1U], pcm[2U * i], "Right sample %u not the left", i);
	}
}

/* Blocks that are not a power of two samples are refused at negotiation */
ZTEST_F(test_aud_fft, test_fft_refuses_odd_length)
{
	struct mpipe_structure caps;

	fft_pipeline_build(fixture, 1U, false);

	/* 16 kHz, 10 ms: 160 samples */
	zassert_ok(mpipe_structure_init_fields(
		&caps, MPIPE_MEDIA_AUDIO_PCM, MPIPE_CAPS_SAMPLE_RATE, MPIPE_TYPE_UINT, FFT_RATE,
		MPIPE_CAPS_BIT_WIDTH, MPIPE_TYPE_UINT, 32U, MPIPE_CAPS_NUM_CHANNELS,
		MPIPE_TYPE_UINT, 1U, MPIPE_CAPS_INTERLEAVED, MPIPE_TYPE_BOOLEAN, true,
		MPIPE_CAPS_FRAME_INTERVAL, MPIPE_TYPE_UINT, 10000U, MPIPE_CAPS_END));
	zassert_ok(mpipe_object_set_properties((struct mpipe_object *)&fixture->app_src,
					       MPIPE_PROP_BASE_APP_SRC_CAPS, &caps,
					       MPIPE_PROP_LIST_END));

	zassert_not_equal(mpipe_element_set_state((struct mpipe_element *)&fixture->pipeline,
						  MPIPE_STATE_PLAYING),
			  0, "Blocks of 160 samples accepted");
}
