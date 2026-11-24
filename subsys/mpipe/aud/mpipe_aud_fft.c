/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>

#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/util.h>

#include <zephyr/mpipe/mpipe_dt.h>
#include <zephyr/mpipe/mpipe_structure.h>

#include <zephyr/mpipe/aud/mpipe_aud.h>
#include <zephyr/mpipe/aud/mpipe_aud_fft.h>

#include "naturedsp/mpipe_aud_naturedsp.h"

LOG_MODULE_REGISTER(mpipe_aud_fft, CONFIG_MPIPE_LOG_LEVEL);

/* Most channels of a block: ifft writes them back to the two sides of a stereo block */
#define AUD_FFT_MAX_CHANNELS 2U

/* Longest transform, the work memory is sized for it */
#define AUD_FFT_MAX_SIZE CONFIG_MPIPE_AUD_FFT_MAX_SIZE

/* Shortest transform of the C implementation */
#define AUD_FFT_MIN_SIZE 4U

/* PCM full scale: 32-bit samples are mapped to [-1, 1) and back */
#define AUD_FFT_PCM_SCALE 2147483648.0f

#define AUD_FFT_PI 3.14159265358979f

/* Bytes of a PCM block of ch channels of n samples, interleaved */
#define AUD_FFT_PCM_SIZE(ch, n) ((uint32_t)(n) * sizeof(int32_t) * (uint32_t)(ch))

/* Bins of a transform of n points, and bytes of the spectra of ch channels */
#define AUD_FFT_BINS(n)          ((uint32_t)(n) / 2U + 1U)
#define AUD_FFT_SPEC_SIZE(ch, n) (AUD_FFT_BINS(n) * 2U * sizeof(float) * (uint32_t)(ch))

/* Largest block either element writes */
#define AUD_FFT_OUT_MAX                                                                            \
	MAX(AUD_FFT_SPEC_SIZE(AUD_FFT_MAX_CHANNELS, AUD_FFT_MAX_SIZE),                             \
	    AUD_FFT_PCM_SIZE(AUD_FFT_MAX_CHANNELS, AUD_FFT_MAX_SIZE))

BUILD_ASSERT(AUD_FFT_MAX_SIZE >= AUD_FFT_MIN_SIZE);
BUILD_ASSERT(IS_POWER_OF_TWO(AUD_FFT_MAX_SIZE),
	     "CONFIG_MPIPE_AUD_FFT_MAX_SIZE must be a power of two");

/* Output blocks of every fft and ifft element, when downstream proposes no pool */
NET_BUF_POOL_FIXED_DEFINE(mpipe_aud_fft_pool, CONFIG_MPIPE_AUD_FFT_BUF_NUM, AUD_FFT_OUT_MAX,
			  sizeof(struct mpipe_buffer_meta), mpipe_buffer_destroy);

/*
 * Twiddle factors e^(-2 pi i k / MAX_SIZE) for k < MAX_SIZE / 2. A transform
 * of n points takes every (MAX_SIZE / n)-th of them.
 */
static float cos_tab[AUD_FFT_MAX_SIZE / 2U];
static float sin_tab[AUD_FFT_MAX_SIZE / 2U];
static bool tables_ready;

/* Work memory of the transform running, shared: the pipeline serializes the elements */
static float work_re[AUD_FFT_MAX_SIZE];
static float work_im[AUD_FFT_MAX_SIZE];

static int adhoc_init(void)
{
	if (tables_ready) {
		return 0;
	}

	for (uint32_t k = 0U; k < AUD_FFT_MAX_SIZE / 2U; k++) {
		float angle = 2.0f * AUD_FFT_PI * (float)k / (float)AUD_FFT_MAX_SIZE;

		cos_tab[k] = cosf(angle);
		sin_tab[k] = sinf(angle);
	}

	tables_ready = true;

	return 0;
}

static bool adhoc_size_ok(uint32_t n)
{
	return n >= AUD_FFT_MIN_SIZE && n <= AUD_FFT_MAX_SIZE && IS_POWER_OF_TWO(n);
}

/*
 * In-place radix-2 complex FFT of n points on the work memory. sign is -1
 * for the forward transform and +1 for the inverse one, left unscaled.
 */
static void adhoc_run(uint32_t n, float sign)
{
	uint32_t j = 0U;

	for (uint32_t i = 1U; i < n; i++) {
		uint32_t bit = n >> 1;

		while ((j & bit) != 0U) {
			j ^= bit;
			bit >>= 1;
		}
		j |= bit;

		if (i < j) {
			float tmp = work_re[i];

			work_re[i] = work_re[j];
			work_re[j] = tmp;
			tmp = work_im[i];
			work_im[i] = work_im[j];
			work_im[j] = tmp;
		}
	}

	for (uint32_t len = 2U; len <= n; len <<= 1) {
		uint32_t half = len >> 1;
		uint32_t step = AUD_FFT_MAX_SIZE / len;

		for (uint32_t i = 0U; i < n; i += len) {
			for (uint32_t m = 0U; m < half; m++) {
				float wr = cos_tab[m * step];
				float wi = sign * sin_tab[m * step];
				uint32_t a = i + m;
				uint32_t b = a + half;
				float tr = work_re[b] * wr - work_im[b] * wi;
				float ti = work_re[b] * wi + work_im[b] * wr;

				work_re[b] = work_re[a] - tr;
				work_im[b] = work_im[a] - ti;
				work_re[a] += tr;
				work_im[a] += ti;
			}
		}
	}
}

/* A sample scaled to the 32-bit range, as 32-bit PCM, clamped */
static int32_t aud_fft_to_pcm(float s)
{
	if (s >= AUD_FFT_PCM_SCALE) {
		return INT32_MAX;
	}

	if (s <= -AUD_FFT_PCM_SCALE) {
		return INT32_MIN;
	}

	return (int32_t)s;
}

/*
 * Transform n samples of one channel of pcm, read stride samples apart.
 * bins receives n / 2 + 1 pairs of real and imaginary parts: the plain DFT of
 * the samples mapped to [-1, 1), with no window and no overlap.
 */
static void adhoc_forward(uint32_t n, const int32_t *pcm, uint32_t stride, float *bins)
{
	for (uint32_t i = 0U; i < n; i++) {
		work_re[i] = (float)pcm[i * stride] / AUD_FFT_PCM_SCALE;
		work_im[i] = 0.0f;
	}

	adhoc_run(n, -1.0f);

	for (uint32_t k = 0U; k <= n / 2U; k++) {
		bins[2U * k] = work_re[k];
		bins[2U * k + 1U] = work_im[k];
	}
}

/*
 * Transform n / 2 + 1 pairs of bins back to n samples of one channel,
 * clamped to the 32-bit range and written stride samples apart in pcm.
 */
static void adhoc_inverse(uint32_t n, const float *bins, int32_t *pcm, uint32_t stride)
{
	/* The spectrum of a real signal: bin n - k is the conjugate of bin k */
	for (uint32_t k = 0U; k <= n / 2U; k++) {
		work_re[k] = bins[2U * k];
		work_im[k] = bins[2U * k + 1U];
	}

	for (uint32_t k = 1U; k < n / 2U; k++) {
		work_re[n - k] = work_re[k];
		work_im[n - k] = -work_im[k];
	}

	adhoc_run(n, 1.0f);

	for (uint32_t i = 0U; i < n; i++) {
		pcm[i * stride] = aud_fft_to_pcm((work_re[i] / (float)n) * AUD_FFT_PCM_SCALE);
	}
}

/* The transforms come from the NatureDSP library when it is selected, else from the C code above */
static int aud_fft_lib_init(void)
{
	if (IS_ENABLED(CONFIG_MPIPE_AUD_DSP_LIBRARY_NATUREDSP)) {
		return mpipe_aud_naturedsp_fft_init();
	}

	return adhoc_init();
}

static bool aud_fft_lib_size_ok(uint32_t n)
{
	if (IS_ENABLED(CONFIG_MPIPE_AUD_DSP_LIBRARY_NATUREDSP)) {
		return mpipe_aud_naturedsp_fft_size_ok(n);
	}

	return adhoc_size_ok(n);
}

static void aud_fft_lib_forward(uint32_t n, const int32_t *pcm, uint32_t stride, float *bins)
{
	if (IS_ENABLED(CONFIG_MPIPE_AUD_DSP_LIBRARY_NATUREDSP)) {
		mpipe_aud_naturedsp_fft_forward(n, pcm, stride, bins);
		return;
	}

	adhoc_forward(n, pcm, stride, bins);
}

static void aud_fft_lib_inverse(uint32_t n, const float *bins, int32_t *pcm, uint32_t stride)
{
	if (IS_ENABLED(CONFIG_MPIPE_AUD_DSP_LIBRARY_NATUREDSP)) {
		mpipe_aud_naturedsp_fft_inverse(n, bins, pcm, stride);
		return;
	}

	adhoc_inverse(n, bins, pcm, stride);
}

static const struct mpipe_aud_fft *aud_fft_of(const struct mpipe_aud_transform *t)
{
	return CONTAINER_OF(t, const struct mpipe_aud_fft, base);
}

/* The media and layout of the pad of each element in direction dir */
static void aud_fft_pad_format(const struct mpipe_aud_transform *t, enum mpipe_pad_direction dir,
			       uint8_t *media, bool *interleaved)
{
	bool spectrum = (dir == MPIPE_PAD_SRC) != aud_fft_of(t)->inverse;

	*media = spectrum ? MPIPE_MEDIA_AUDIO_FFT : MPIPE_MEDIA_AUDIO_PCM;
	*interleaved = !spectrum;
}

/* The channels cross fft unchanged; ifft makes stereo of 1 or 2 channels */
static enum mpipe_aud_transform_channels aud_fft_channels(const struct mpipe_aud_transform *t,
							  enum mpipe_pad_direction dir)
{
	if (!aud_fft_of(t)->inverse) {
		return MPIPE_AUD_TRANSFORM_CH_SAME;
	}

	return (dir == MPIPE_PAD_SRC) ? MPIPE_AUD_TRANSFORM_CH_MAX : MPIPE_AUD_TRANSFORM_CH_ANY;
}

static int aud_fft_start(struct mpipe_aud_transform *t, uint32_t rate, uint32_t samples,
			 uint32_t channels)
{
	ARG_UNUSED(t);
	ARG_UNUSED(rate);
	ARG_UNUSED(channels);

	if (!aud_fft_lib_size_ok(samples)) {
		LOG_ERR("Blocks of %u samples: the FFT takes a power of two up to %u", samples,
			AUD_FFT_MAX_SIZE);
		return -EINVAL;
	}

	return 0;
}

static uint32_t aud_fft_in_size(const struct mpipe_aud_transform *t)
{
	return aud_fft_of(t)->inverse ? AUD_FFT_SPEC_SIZE(t->channels, t->samples)
				      : AUD_FFT_PCM_SIZE(t->channels, t->samples);
}

static uint32_t aud_fft_out_size(const struct mpipe_aud_transform *t)
{
	return aud_fft_of(t)->inverse ? AUD_FFT_PCM_SIZE(AUD_FFT_MAX_CHANNELS, t->samples)
				      : AUD_FFT_SPEC_SIZE(t->channels, t->samples);
}

static void aud_fft_run(struct mpipe_aud_transform *t, const void *in, void *out)
{
	uint32_t n = t->samples;

	if (!aud_fft_of(t)->inverse) {
		const int32_t *pcm = in;
		float *bins = out;

		/* Channel ch is every channels-th sample, from sample ch */
		for (uint8_t ch = 0U; ch < t->channels; ch++) {
			aud_fft_lib_forward(n, &pcm[ch], t->channels,
					    &bins[ch * 2U * AUD_FFT_BINS(n)]);
		}

		return;
	}

	const float *bins = in;
	int32_t *pcm = out;

	/* Left, then right from the second spectrum, or a copy of the left */
	aud_fft_lib_inverse(n, bins, &pcm[0], AUD_FFT_MAX_CHANNELS);

	if (t->channels == AUD_FFT_MAX_CHANNELS) {
		aud_fft_lib_inverse(n, &bins[2U * AUD_FFT_BINS(n)], &pcm[1], AUD_FFT_MAX_CHANNELS);
	} else {
		for (uint32_t i = 0U; i < n; i++) {
			pcm[2U * i + 1U] = pcm[2U * i];
		}
	}
}

static const struct mpipe_aud_transform_ops aud_fft_ops = {
	.rate_min = 1U,
	.rate_max = UINT32_MAX,
	.max_channels = AUD_FFT_MAX_CHANNELS,
	.pad_format = aud_fft_pad_format,
	.channels = aud_fft_channels,
	.start = aud_fft_start,
	.in_size = aud_fft_in_size,
	.out_size = aud_fft_out_size,
	.run = aud_fft_run,
};

static int aud_fft_common_init(struct mpipe_aud_fft *fft, uint8_t id, bool inverse)
{
	int ret;

	__ASSERT_NO_MSG(fft != NULL);

	ret = aud_fft_lib_init();
	if (ret != 0) {
		return -ENODEV;
	}

	fft->inverse = inverse;

	return mpipe_aud_transform_init(&fft->base, id, inverse ? "aud_ifft" : "aud_fft",
					&aud_fft_ops, &mpipe_aud_fft_pool, sizeof(float),
					CONFIG_MPIPE_AUD_FFT_BUF_NUM);
}

int mpipe_aud_fft_init(struct mpipe_aud_fft *fft, uint8_t id)
{
	return aud_fft_common_init(fft, id, false);
}

int mpipe_aud_ifft_init(struct mpipe_aud_fft *fft, uint8_t id)
{
	return aud_fft_common_init(fft, id, true);
}

#define DT_DRV_COMPAT zephyr_mpipe_aud_fft

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)
static int mpipe_aud_fft_dt_init(const struct mpipe_dt_element *dt)
{
	return mpipe_aud_fft_init((struct mpipe_aud_fft *)dt->element, dt->id);
}

#define MPIPE_AUD_FFT_DT_DEFINE(inst)                                                              \
	static struct mpipe_aud_fft mpipe_aud_fft_##inst;                                          \
	MPIPE_DT_INST_ELEMENT_DEFINE(inst, &mpipe_aud_fft_##inst, mpipe_aud_fft_dt_init, NULL);

DT_INST_FOREACH_STATUS_OKAY(MPIPE_AUD_FFT_DT_DEFINE)
#endif

#undef DT_DRV_COMPAT
#define DT_DRV_COMPAT zephyr_mpipe_aud_ifft

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)
static int mpipe_aud_ifft_dt_init(const struct mpipe_dt_element *dt)
{
	return mpipe_aud_ifft_init((struct mpipe_aud_fft *)dt->element, dt->id);
}

#define MPIPE_AUD_IFFT_DT_DEFINE(inst)                                                             \
	static struct mpipe_aud_fft mpipe_aud_ifft_##inst;                                         \
	MPIPE_DT_INST_ELEMENT_DEFINE(inst, &mpipe_aud_ifft_##inst, mpipe_aud_ifft_dt_init, NULL);

DT_INST_FOREACH_STATUS_OKAY(MPIPE_AUD_IFFT_DT_DEFINE)
#endif
