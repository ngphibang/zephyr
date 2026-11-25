/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Microphone -> gain -> FFT -> IFFT -> gain -> codec, as an mpipe pipeline:
 *
 *   dmic_src -> caps_filter -> queue -> hifi4 -> i2s_sink
 *
 * hifi4 is an audio transform client: over eRPC, it runs the sub-pipeline
 * of remote/src/main.c on the HiFi4,
 *
 *   app_src -> gain -> fft -> ifft -> gain -> app_sink
 *
 * so each block crosses to the HiFi4 and back once. fft computes one
 * spectrum per microphone channel, and ifft turns them back into the two
 * channels of the codec.
 *
 * The two gains are properties of that sub-pipeline: main() sets them once
 * before playing, the shell command "gain" reads and changes them while the
 * pipeline runs.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/shell/shell.h>

#include <zephyr/mpipe/mpipe.h>
#include <zephyr/mpipe/aud/mpipe_aud.h>
#include <zephyr/mpipe/aud/mpipe_aud_dmic_src.h>
#include <zephyr/mpipe/aud/mpipe_aud_i2s_codec_sink.h>
#include <zephyr/mpipe/aud/mpipe_aud_src.h>
#include <zephyr/mpipe/aud/mpipe_aud_transform_client.h>
#include <zephyr/mpipe/base/mpipe_caps_filter.h>
#include <zephyr/mpipe/base/mpipe_queue.h>
#include <zephyr/mpipe/erpc/mpipe_erpc_aud.h>
#include <zephyr/mpipe/utils/mpipe_player.h>

#include <dsp.h>

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

/* Element IDs (values are arbitrary; only uniqueness within the pipeline matters) */
enum {
	PIPE_ID,
	DMIC_SRC_ID,
	CAPS_FILTER_ID,
	QUEUE_ID,
	HIFI4_ID,
	I2S_SINK_ID,
};

/* Samples in one block, as the microphone source counts them */
#define BLOCK_SAMPLES                                                                              \
	((uint32_t)(((uint64_t)DMIC_FFT_I2S_SAMPLE_RATE * DMIC_FFT_I2S_FRAME_INTERVAL_US) /        \
		    USEC_PER_SEC))

/* One block of the codec stream: 32-bit stereo */
#define TX_BLOCK_SIZE (BLOCK_SAMPLES * sizeof(int32_t) * 2U)

/*
 * Blocks of the codec stream: the sink primes 3 before it starts, the I2S
 * driver queues CONFIG_I2S_TX_BLOCK_COUNT and its DMA holds the one it plays.
 */
#define TX_BLOCK_COUNT 6U

/*
 * The DMIC source takes its blocks from this slab, as in the dmic_i2s sample.
 * Kept uncached because the audio DMA writes it.
 */
__nocache struct k_mem_slab mem_slab;

/*
 * The I2S sink copies each block from the HiFi4 into this slab: the DMA
 * reads it, so it is uncached too.
 */
K_MEM_SLAB_DEFINE_IN_SECT_STATIC(tx_slab, __nocache, TX_BLOCK_SIZE, TX_BLOCK_COUNT, 32);

static struct mpipe pipe;
static struct mpipe_aud_dmic_src dmic_src;
static struct mpipe_caps_filter caps_filter;
static struct mpipe_queue queue;
static struct mpipe_aud_transform_client hifi4;
static struct mpipe_aud_i2s_codec_sink i2s_sink;
static struct mpipe_player player;

/* Set once both gains have their startup value: the shell may change them from then on */
static atomic_t gains_ready;

#if defined(CONFIG_SHELL)

/* prop is the client property of one gain of the HiFi4 sub-pipeline */
static int gain_stage_get(const struct shell *sh, uint32_t prop, const char *name)
{
	int32_t percent;
	int ret;

	ret = mpipe_object_get_properties((struct mpipe_object *)&hifi4, prop, &percent,
					  MPIPE_PROP_LIST_END);
	if (ret != 0) {
		shell_error(sh, "%s: HiFi4 did not give the gain (%d)", name, ret);
		return ret;
	}

	shell_print(sh, "%s: %d %%", name, (int)percent);

	return 0;
}

static int gain_stage_set(const struct shell *sh, uint32_t prop, const char *name,
			  int32_t percent)
{
	int ret;

	ret = mpipe_object_set_properties((struct mpipe_object *)&hifi4, prop,
					  MPIPE_PROP_INT(percent), MPIPE_PROP_LIST_END);
	if (ret != 0) {
		shell_error(sh, "%s: HiFi4 refused %d %% (%d)", name, (int)percent, ret);
		return ret;
	}

	shell_print(sh, "%s: %d %%", name, (int)percent);

	return 0;
}

/*
 * gain                          print the gain of both stages
 * gain <percent> [in|out|both]  set it, from the next block; both by default
 *
 * The HiFi4 checks the range (0 to 10000). The call goes over eRPC like the
 * processing calls of the sub-pipeline, which the backend serializes with it.
 */
static int cmd_gain(const struct shell *sh, size_t argc, char **argv)
{
	bool set_in = true;
	bool set_out = true;
	int32_t percent;
	long value;
	int err = 0;
	int ret = 0;

	if (atomic_get(&gains_ready) == 0) {
		shell_error(sh, "The HiFi4 stages are not set up");
		return -EAGAIN;
	}

	if (argc == 1) {
		ret = gain_stage_get(sh, MPIPE_PROP_AUD_REMOTE_GAIN_PERCENT, "in");
		if (ret == 0) {
			ret = gain_stage_get(sh, MPIPE_PROP_AUD_REMOTE_OUT_GAIN_PERCENT, "out");
		}

		return ret;
	}

	if (argc == 3) {
		if (strcmp(argv[2], "in") == 0) {
			set_out = false;
		} else if (strcmp(argv[2], "out") == 0) {
			set_in = false;
		} else if (strcmp(argv[2], "both") != 0) {
			shell_error(sh, "Unknown stage %s: in, out or both", argv[2]);
			return -EINVAL;
		}
	}

	value = shell_strtol(argv[1], 10, &err);
	percent = (int32_t)value;
	if (err != 0 || (long)percent != value) {
		shell_error(sh, "Not a gain in percent: %s", argv[1]);
		return -EINVAL;
	}

	if (set_in) {
		ret = gain_stage_set(sh, MPIPE_PROP_AUD_REMOTE_GAIN_PERCENT, "in", percent);
	}

	if (ret == 0 && set_out) {
		ret = gain_stage_set(sh, MPIPE_PROP_AUD_REMOTE_OUT_GAIN_PERCENT, "out", percent);
	}

	return ret;
}

SHELL_CMD_ARG_REGISTER(gain, NULL,
		       "HiFi4 gains: print, or set <percent> [in|out|both] (default both)",
		       cmd_gain, 1, 2);

#endif /* CONFIG_SHELL */

/* Endpoint of the server on the HiFi4 (CONFIG_ERPC_ENDPOINT_NAME of remote/prj.conf) */
#define HIFI4_ENDPOINT "mpipe_aud"

/* The one pipeline of that endpoint: its function 0 */
#define HIFI4_FUNCTION 0U

int main(void)
{
	uint8_t queue_size = 2U;
	enum mpipe_base_queue_leak queue_leak = MPIPE_BASE_QUEUE_LEAK_OLDEST;
	/* From SB_CONFIG_DMIC_FFT_I2S_GAIN_PERCENT, through dmic_fft_i2s.cmake */
	int32_t gain_percent = DMIC_FFT_I2S_GAIN_PERCENT;
	struct mpipe_aud_rpc_channel channel;
	struct mpipe_structure caps;
	int ret;

	ret = mpipe_pipeline_init(&pipe, PIPE_ID);
	if (ret != 0) {
		goto err;
	}

	ret = mpipe_aud_dmic_src_init(&dmic_src, DMIC_SRC_ID);
	if (ret != 0) {
		goto err;
	}

	ret = mpipe_object_set_properties((struct mpipe_object *)&dmic_src,
					  MPIPE_PROP_AUD_SRC_SLAB_PTR, &mem_slab,
					  MPIPE_PROP_LIST_END);
	if (ret != 0) {
		goto err;
	}

	ret = mpipe_caps_filter_init(&caps_filter, CAPS_FILTER_ID);
	if (ret != 0) {
		goto err;
	}

	/*
	 * The PCM format the HiFi4 takes: 32-bit, the only width the MICFIL
	 * driver produces, the two microphones interleaved. The DMIC_FFT_I2S_*
	 * values come from dmic_fft_i2s.cmake, set by sysbuild for both images.
	 */
	ret = mpipe_structure_init_fields(&caps, MPIPE_MEDIA_AUDIO_PCM, MPIPE_CAPS_SAMPLE_RATE,
					  MPIPE_TYPE_UINT, DMIC_FFT_I2S_SAMPLE_RATE,
					  MPIPE_CAPS_BIT_WIDTH, MPIPE_TYPE_UINT, 32U,
					  MPIPE_CAPS_NUM_CHANNELS, MPIPE_TYPE_UINT, 2U,
					  MPIPE_CAPS_FRAME_INTERVAL, MPIPE_TYPE_UINT,
					  DMIC_FFT_I2S_FRAME_INTERVAL_US, MPIPE_CAPS_END);
	if (ret != 0) {
		goto err;
	}

	ret = mpipe_object_set_properties((struct mpipe_object *)&caps_filter,
					  MPIPE_PROP_BASE_CAPS_FILTER_CAPS, &caps,
					  MPIPE_PROP_LIST_END);
	if (ret != 0) {
		goto err;
	}

	/*
	 * The queue runs the HiFi4 sub-pipeline and the playback on a thread
	 * of their own. When they fall behind, it drops the oldest block
	 * instead of holding the capture: MICFIL stops when it runs out of
	 * blocks.
	 */
	ret = mpipe_queue_init(&queue, QUEUE_ID);
	if (ret != 0) {
		goto err;
	}

	ret = mpipe_object_set_properties((struct mpipe_object *)&queue,
					  MPIPE_PROP_BASE_QUEUE_SIZE, MPIPE_PROP_INT(queue_size),
					  MPIPE_PROP_BASE_QUEUE_LEAK, MPIPE_PROP_INT(queue_leak),
					  MPIPE_PROP_LIST_END);
	if (ret != 0) {
		goto err;
	}

	ret = mpipe_aud_i2s_codec_sink_init(&i2s_sink, I2S_SINK_ID);
	if (ret != 0) {
		goto err;
	}

	ret = mpipe_object_set_properties((struct mpipe_object *)&i2s_sink,
					  MPIPE_PROP_AUD_SINK_SLAB_PTR, &tx_slab,
					  MPIPE_PROP_LIST_END);
	if (ret != 0) {
		goto err;
	}

	ret = mpipe_bin_add((struct mpipe_bin *)&pipe, (struct mpipe_element *)&dmic_src,
			    (struct mpipe_element *)&caps_filter, (struct mpipe_element *)&queue,
			    (struct mpipe_element *)&i2s_sink, NULL);
	if (ret != 0) {
		LOG_ERR("Failed to add elements (%d)", ret);
		goto err;
	}

	ret = mpipe_element_link((struct mpipe_element *)&dmic_src,
				 (struct mpipe_element *)&caps_filter,
				 (struct mpipe_element *)&queue, NULL);
	if (ret != 0) {
		LOG_ERR("Failed to link elements (%d)", ret);
		goto err;
	}

	/* The HiFi4 sub-pipeline, between the queue and the codec */
	dsp_start();

	/* The channel brings up eRPC; the element does not call the HiFi4 yet */
	ret = mpipe_erpc_aud_channel_get(NULL, HIFI4_ENDPOINT, HIFI4_FUNCTION, &channel);
	if (ret == 0) {
		ret = mpipe_aud_transform_client_init(&hifi4, HIFI4_ID, &channel);
	}

	if (ret != 0) {
		LOG_ERR("Failed to set up the HiFi4 element (%d)", ret);
		goto err;
	}

	ret = mpipe_bin_add((struct mpipe_bin *)&pipe, (struct mpipe_element *)&hifi4, NULL);
	if (ret != 0) {
		LOG_ERR("Failed to add the HiFi4 element (%d)", ret);
		goto err;
	}

	ret = mpipe_element_link((struct mpipe_element *)&queue, (struct mpipe_element *)&hifi4,
				 (struct mpipe_element *)&i2s_sink, NULL);
	if (ret != 0) {
		LOG_ERR("Failed to link the HiFi4 element (%d)", ret);
		goto err;
	}

	/*
	 * The element opens function 0 on the HiFi4 when the pipeline goes to
	 * PAUSED, and asks for what the buffers of that pipeline need with
	 * the format: the HiFi4 answers once booted.
	 */
	ret = mpipe_element_set_state((struct mpipe_element *)&pipe, MPIPE_STATE_PAUSED);
	if (ret != 0) {
		LOG_ERR("HiFi4 did not answer or refused the pipeline (%d)", ret);
		goto err;
	}

	LOG_INF("HiFi4 ready");

	/* Both gains of the sub-pipeline start at the same value, before the first block */
	ret = mpipe_object_set_properties(
		(struct mpipe_object *)&hifi4, MPIPE_PROP_AUD_REMOTE_GAIN_PERCENT,
		MPIPE_PROP_INT(gain_percent), MPIPE_PROP_AUD_REMOTE_OUT_GAIN_PERCENT,
		MPIPE_PROP_INT(gain_percent), MPIPE_PROP_LIST_END);
	if (ret != 0) {
		LOG_ERR("HiFi4 refused a gain of %d %% (%d)", (int)gain_percent, ret);
		goto err;
	}

	atomic_set(&gains_ready, 1);

	LOG_INF("Gain (%d %%), FFT, IFFT and gain computed on HiFi4", (int)gain_percent);

	ret = mpipe_player_init(&player, &pipe);
	if (ret != 0) {
		LOG_ERR("Failed to init player (%d)", ret);
		goto err;
	}

	LOG_INF("Loopback started");

	(void)mpipe_player_play(&player);
	(void)mpipe_player_wait_quit(&player);
	(void)mpipe_player_deinit(&player);

	return 0;

err:
	LOG_ERR("Aborting sample (%d)", ret);

	return 0;
}
