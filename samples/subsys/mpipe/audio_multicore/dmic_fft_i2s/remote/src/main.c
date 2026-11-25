/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * HiFi4 side of dmic_fft_i2s: the sub-pipeline the client element of the
 * Cortex-M33 runs here,
 *
 *   app_src -> in_gain -> fft -> ifft -> out_gain -> app_sink
 *
 * built at boot and served by the audio eRPC binding of the pipeline server
 * as function 0 of its endpoint. One block crosses the cores once: the four
 * elements run one after the other on this core. The client sets the gain of
 * in_gain with MPIPE_AUD_REMOTE_PROP_GAIN_PERCENT and that of out_gain with
 * MPIPE_AUD_REMOTE_PROP_OUT_GAIN_PERCENT.
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <zephyr/mpipe/mpipe.h>
#include <zephyr/mpipe/base/mpipe_app_sink.h>
#include <zephyr/mpipe/base/mpipe_app_src.h>
#include <zephyr/mpipe/aud/mpipe_aud_fft.h>
#include <zephyr/mpipe/aud/mpipe_aud_gain.h>
#include <zephyr/mpipe/aud/mpipe_aud_rpc.h>
#include <zephyr/mpipe/erpc/mpipe_erpc_aud.h>
#include <zephyr/mpipe/utils/mpipe_pipeline_server.h>

LOG_MODULE_REGISTER(dmic_fft_i2s_remote, LOG_LEVEL_INF);

/* Element IDs (values are arbitrary; only uniqueness within the pipeline matters) */
enum {
	PIPE_ID,
	SRC_ID,
	IN_GAIN_ID,
	FFT_ID,
	IFFT_ID,
	OUT_GAIN_ID,
	SINK_ID,
};

/* Range of both gains, in percent, as MPIPE_AUD_REMOTE_PROP_GAIN_PERCENT documents it */
#define GAIN_PERCENT_MIN 0
#define GAIN_PERCENT_MAX 10000

static struct mpipe pipe;
static struct mpipe_app_src src;
static struct mpipe_aud_gain in_gain;
static struct mpipe_aud_fft fft;
static struct mpipe_aud_fft ifft;
static struct mpipe_aud_gain out_gain;
static struct mpipe_app_sink sink;

static int pipeline_build(void)
{
	int ret;

	ret = mpipe_pipeline_init(&pipe, PIPE_ID);
	if (ret == 0) {
		ret = mpipe_app_src_init(&src, SRC_ID);
	}
	if (ret == 0) {
		ret = mpipe_aud_gain_init(&in_gain, IN_GAIN_ID);
	}
	if (ret == 0) {
		ret = mpipe_aud_fft_init(&fft, FFT_ID);
	}
	if (ret == 0) {
		ret = mpipe_aud_ifft_init(&ifft, IFFT_ID);
	}
	if (ret == 0) {
		ret = mpipe_aud_gain_init(&out_gain, OUT_GAIN_ID);
	}
	if (ret == 0) {
		ret = mpipe_app_sink_init(&sink, SINK_ID);
	}
	if (ret == 0) {
		ret = mpipe_bin_add((struct mpipe_bin *)&pipe, (struct mpipe_element *)&src,
				    (struct mpipe_element *)&in_gain, (struct mpipe_element *)&fft,
				    (struct mpipe_element *)&ifft,
				    (struct mpipe_element *)&out_gain,
				    (struct mpipe_element *)&sink, NULL);
	}
	if (ret == 0) {
		ret = mpipe_element_link((struct mpipe_element *)&src,
					 (struct mpipe_element *)&in_gain,
					 (struct mpipe_element *)&fft,
					 (struct mpipe_element *)&ifft,
					 (struct mpipe_element *)&out_gain,
					 (struct mpipe_element *)&sink, NULL);
	}
	if (ret == 0) {
		ret = mpipe_element_set_state((struct mpipe_element *)&pipe, MPIPE_STATE_READY);
	}

	return ret;
}

int main(void)
{
	static struct mpipe_pipeline_server server;
	static struct mpipe_pipeline_server *const servers[] = {&server};
	/* Instance 0 is the only pipeline: each wire key names one gain element of it */
	static const struct mpipe_erpc_aud_prop props[] = {
		{
			.instance = 0U,
			.key = MPIPE_AUD_REMOTE_PROP_GAIN_PERCENT,
			.object = (struct mpipe_object *)&in_gain,
			.prop = MPIPE_PROP_AUD_TRANSFORM_GAIN,
			.min = GAIN_PERCENT_MIN,
			.max = GAIN_PERCENT_MAX,
		},
		{
			.instance = 0U,
			.key = MPIPE_AUD_REMOTE_PROP_OUT_GAIN_PERCENT,
			.object = (struct mpipe_object *)&out_gain,
			.prop = MPIPE_PROP_AUD_TRANSFORM_GAIN,
			.min = GAIN_PERCENT_MIN,
			.max = GAIN_PERCENT_MAX,
		},
	};
	int ret;

	LOG_INF("[DSP] dmic_fft_i2s remote on %s/%s", CONFIG_BOARD, CONFIG_BOARD_QUALIFIERS);

	ret = pipeline_build();
	if (ret == 0) {
		ret = mpipe_pipeline_server_init(&server, &pipe, &src, &sink);
	}

	if (ret != 0) {
		LOG_ERR("[DSP] Failed to build the pipeline (%d)", ret);
		return 0;
	}

	LOG_INF("[DSP] Pipeline: app_src -> gain -> fft -> ifft -> gain -> app_sink");

	mpipe_erpc_aud_server_set_props(props, ARRAY_SIZE(props));

	ret = mpipe_erpc_aud_server_run(servers, ARRAY_SIZE(servers), NULL,
					CONFIG_ERPC_ENDPOINT_NAME);
	LOG_ERR("[DSP] eRPC server stopped (%d)", ret);

	return 0;
}
