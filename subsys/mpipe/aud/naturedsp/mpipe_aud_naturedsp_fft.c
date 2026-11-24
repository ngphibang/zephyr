/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * FFT on the Cadence NatureDSP library for HiFi4: single precision
 * fft_realf_ie / ifft_realf_ie. NatureDSP is a prebuilt library outside the
 * tree, named by NATUREDSP_DIR at build time.
 *
 * mpipe_aud_naturedsp_fft_init() checks each length once against a signal whose
 * spectrum is known and measures the gain of the inverse transform, which
 * the manual does not give for the float functions; a length that fails is
 * refused, so a wrong library never produces wrong audio.
 *
 * The image is linked with --no-relax: GNU ld relaxation moves the
 * zero-overhead loops of the library off the alignment the Cadence tools
 * gave them, and fft_realf_ie then faults.
 */

#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include "NatureDSP_Signal_fft.h"

#include "mpipe_aud_naturedsp.h"

LOG_MODULE_REGISTER(mpipe_aud_naturedsp, CONFIG_MPIPE_LOG_LEVEL);

#define DSP_PI 3.14159265358979f

/* PCM full scale: 32-bit samples are mapped to [-1, 1) and back */
#define NDSP_PCM_SCALE 2147483648.0f

/* Shortest transform of the library */
#define DSP_MIN_SIZE 32U

/* Largest error of the check, relative to the signal power */
#define DSP_CHECK_MAX_DB (-100.0f)

/* How close the measured inverse gain must be to one of the expected values */
#define DSP_GAIN_TOLERANCE 1.0e-3f

#define DSP_MAX_SIZE CONFIG_MPIPE_AUD_FFT_MAX_SIZE
#define DSP_MAX_BINS (DSP_MAX_SIZE / 2U + 1U)

BUILD_ASSERT(DSP_MAX_SIZE >= DSP_MIN_SIZE, "NatureDSP takes transforms of 32 points or more");
BUILD_ASSERT(IS_POWER_OF_TWO(DSP_MAX_SIZE), "the longest transform must be a power of two");
BUILD_ASSERT(sizeof(complex_float) == 2U * sizeof(float), "complex_float is two floats");

/*
 * Twiddle factors of a complex FFT of DSP_MAX_SIZE points, in the layout of
 * twdf_ie() of the NatureDSP manual: for k < DSP_MAX_SIZE / 4, w^k, w^2k and
 * w^3k with w = e^(-2 pi i / DSP_MAX_SIZE). A transform of n points reads
 * every (DSP_MAX_SIZE / n)-th entry.
 */
static float twd_tab[2U * 3U * (DSP_MAX_SIZE / 4U)] __aligned(8);

/* Library buffers, 8-byte aligned and never overlapping; the library overwrites its input */
static float time_buf[DSP_MAX_SIZE] __aligned(8);
static float spec_buf[2U * DSP_MAX_BINS] __aligned(8);
static float out_buf[DSP_MAX_SIZE] __aligned(8);

/* Indexed by log2 of the length: the check passed, and 1 / gain of the inverse */
static bool size_ok[32];
static float inv_scale[32];

static bool dsp_ready;

/* A sample scaled to the 32-bit range, as 32-bit PCM, clamped */
static int32_t ndsp_to_pcm(float s)
{
	if (s >= NDSP_PCM_SCALE) {
		return INT32_MAX;
	}

	if (s <= -NDSP_PCM_SCALE) {
		return INT32_MIN;
	}

	return (int32_t)s;
}

static uint32_t log2_of(uint32_t n)
{
	return (uint32_t)__builtin_ctz(n);
}

/* time_buf, overwritten, into spec_buf */
static void ndsp_forward(uint32_t n)
{
	(void)fft_realf_ie((complex_float *)(void *)spec_buf, time_buf,
			   (const complex_float *)(const void *)twd_tab, (int)(DSP_MAX_SIZE / n),
			   (int)n);
}

/* spec_buf, overwritten, into out_buf, unscaled */
static void ndsp_inverse(uint32_t n)
{
	(void)ifft_realf_ie(out_buf, (complex_float *)(void *)spec_buf,
			    (const complex_float *)(const void *)twd_tab, (int)(DSP_MAX_SIZE / n),
			    (int)n);
}

/* The test signal: a DC level, a cosine in bin 1, a sine in bin n/2 - 3 */
#define CHECK_DC  0.125f
#define CHECK_COS 0.5f
#define CHECK_SIN 0.25f

static uint32_t check_sin_bin(uint32_t n)
{
	return n / 2U - 3U;
}

static float check_signal(uint32_t n, uint32_t i)
{
	/* The phase index is reduced first: the angle stays below 2 pi */
	uint32_t sin_phase = (check_sin_bin(n) * i) % n;
	float cos_angle = 2.0f * DSP_PI * (float)i / (float)n;
	float sin_angle = 2.0f * DSP_PI * (float)sin_phase / (float)n;

	return CHECK_DC + CHECK_COS * cosf(cos_angle) + CHECK_SIN * sinf(sin_angle);
}

static float to_db(float num, float den)
{
	if (num <= 0.0f) {
		return -300.0f;
	}

	return 10.0f * log10f(num / den);
}

/*
 * The test signal must give exactly its three bins, and the inverse must
 * give it back with a gain of n, n/2 or 1, which is stored. On failure,
 * *fwd_db, *gain and *inv_db say what was measured.
 */
static int check_size(uint32_t n, float *fwd_db, float *gain, float *inv_db)
{
	const float candidates[] = {(float)n, (float)n / 2.0f, 1.0f};
	uint32_t ks = check_sin_bin(n);
	float err = 0.0f;
	float ref = 0.0f;
	float xy = 0.0f;
	float xx = 0.0f;
	float scale = 0.0f;

	for (uint32_t i = 0U; i < n; i++) {
		time_buf[i] = check_signal(n, i);
	}

	ndsp_forward(n);

	for (uint32_t k = 0U; k <= n / 2U; k++) {
		float re_exp = 0.0f;
		float im_exp = 0.0f;
		float dre;
		float dim;

		if (k == 0U) {
			re_exp = CHECK_DC * (float)n;
		} else if (k == 1U) {
			re_exp = CHECK_COS * (float)n / 2.0f;
		} else if (k == ks) {
			im_exp = -CHECK_SIN * (float)n / 2.0f;
		} else {
			/* Every other bin is zero */
		}

		dre = spec_buf[2U * k] - re_exp;
		dim = spec_buf[2U * k + 1U] - im_exp;
		err += dre * dre + dim * dim;
		ref += re_exp * re_exp + im_exp * im_exp;
	}

	*fwd_db = to_db(err, ref);
	*gain = 0.0f;
	*inv_db = 0.0f;

	if (*fwd_db > DSP_CHECK_MAX_DB) {
		return -EIO;
	}

	/* spec_buf holds the spectrum just checked */
	ndsp_inverse(n);

	for (uint32_t i = 0U; i < n; i++) {
		float x = check_signal(n, i);

		xy += out_buf[i] * x;
		xx += x * x;
	}

	*gain = xy / xx;

	for (size_t c = 0U; c < ARRAY_SIZE(candidates); c++) {
		if (fabsf(*gain / candidates[c] - 1.0f) < DSP_GAIN_TOLERANCE) {
			scale = 1.0f / candidates[c];
			break;
		}
	}

	if (scale == 0.0f) {
		return -EIO;
	}

	err = 0.0f;
	for (uint32_t i = 0U; i < n; i++) {
		float d = out_buf[i] * scale - check_signal(n, i);

		err += d * d;
	}

	*inv_db = to_db(err, xx);

	if (*inv_db > DSP_CHECK_MAX_DB) {
		return -EIO;
	}

	inv_scale[log2_of(n)] = scale;

	return 0;
}

int mpipe_aud_naturedsp_fft_init(void)
{
	float worst_db = -300.0f;
	uint32_t num_ok = 0U;

	if (dsp_ready) {
		return 0;
	}

	for (uint32_t k = 0U; k < DSP_MAX_SIZE / 4U; k++) {
		for (uint32_t m = 1U; m <= 3U; m++) {
			float angle = -2.0f * DSP_PI * (float)(m * k) / (float)DSP_MAX_SIZE;
			uint32_t idx = 2U * (3U * k + (m - 1U));

			twd_tab[idx] = cosf(angle);
			twd_tab[idx + 1U] = sinf(angle);
		}
	}

	for (uint32_t n = DSP_MIN_SIZE; n <= DSP_MAX_SIZE; n *= 2U) {
		float fwd_db;
		float inv_gain;
		float inv_db;

		if (check_size(n, &fwd_db, &inv_gain, &inv_db) != 0) {
			/* Whole numbers only: the printf of the C library may lack float */
			LOG_ERR("FFT of %u points failed its check: forward %d dB, inverse gain "
				"%d/1000 of N, inverse %d dB; refused",
				n, (int)fwd_db, (int)(inv_gain * 1000.0f / (float)n), (int)inv_db);
			continue;
		}

		size_ok[log2_of(n)] = true;
		num_ok++;
		worst_db = MAX(worst_db, MAX(fwd_db, inv_db));
	}

	dsp_ready = true;

	if (num_ok == 0U) {
		LOG_ERR("NatureDSP FFT unusable: every length failed its check");
		return -EIO;
	}

	LOG_INF("NatureDSP FFT: %u lengths from %u to %u points, error <= %d dB", num_ok,
		DSP_MIN_SIZE, DSP_MAX_SIZE, (int)worst_db);

	return 0;
}

bool mpipe_aud_naturedsp_fft_size_ok(uint32_t n)
{
	return n >= DSP_MIN_SIZE && n <= DSP_MAX_SIZE && IS_POWER_OF_TWO(n) &&
	       size_ok[log2_of(n)];
}

void mpipe_aud_naturedsp_fft_forward(uint32_t n, const int32_t *pcm, uint32_t stride, float *bins)
{
	for (uint32_t i = 0U; i < n; i++) {
		time_buf[i] = (float)pcm[i * stride] / NDSP_PCM_SCALE;
	}

	ndsp_forward(n);

	(void)memcpy(bins, spec_buf, 2U * (n / 2U + 1U) * sizeof(float));
}

void mpipe_aud_naturedsp_fft_inverse(uint32_t n, const float *bins, int32_t *pcm, uint32_t stride)
{
	float scale = inv_scale[log2_of(n)] * NDSP_PCM_SCALE;

	(void)memcpy(spec_buf, bins, 2U * (n / 2U + 1U) * sizeof(float));

	ndsp_inverse(n);

	for (uint32_t i = 0U; i < n; i++) {
		pcm[i * stride] = ndsp_to_pcm(out_buf[i] * scale);
	}
}
