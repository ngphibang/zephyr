/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Gain of 32-bit PCM on the Cadence NatureDSP library for HiFi4. The
 * library has no Q16.16 multiply, so the gain G is split into what it
 * takes. With m the most significant bit of G and e = m - 15, G is 2^e
 * times a factor f in [0.5, 1):
 *   - G a power of two, 2^16 or more: x << (e - 1), saturated, exact.
 *   - e <= 0 (gain below 1): x * f, f = G * 2^15 in Q31.
 *   - e > 0: (x * f) << e, f = G * 2^(15 - e) in Q31.
 * vec_scale32x32 rounds the Q31 product, so a sample may differ from
 * (x * G) >> 16 by 2^(e + 1) at most.
 *
 * The library takes no overlapping input and output: the block is worked
 * through a chunk on the stack.
 */

#include <stdint.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "NatureDSP_Signal_vector.h"

#include "mpipe_aud_naturedsp.h"

/* Fraction bits of the gain */
#define GAIN_FRAC_BITS 16

/* Samples of the chunk; the _fast functions take multiples of 4 */
#define GAIN_CHUNK 64U

BUILD_ASSERT((GAIN_CHUNK % 4U) == 0U);

/* The faster functions want both buffers on 8 bytes and a multiple of 4 samples */
static bool gain_fast_ok(const int32_t *y, const int32_t *x, size_t n)
{
	return (n % 4U) == 0U && (((uintptr_t)y | (uintptr_t)x) % 8U) == 0U;
}

static void gain_shift(int32_t *y, const int32_t *x, int32_t t, size_t n)
{
	if (gain_fast_ok(y, x, n)) {
		vec_shift32x32_fast(y, x, (int)t, (int)n);
	} else {
		vec_shift32x32(y, x, (int)t, (int)n);
	}
}

static void gain_scale(int32_t *y, const int32_t *x, int32_t s, size_t n)
{
	if (gain_fast_ok(y, x, n)) {
		vec_scale32x32_fast(y, x, s, (int)n);
	} else {
		vec_scale32x32(y, x, s, (int)n);
	}
}

void mpipe_aud_naturedsp_gain32(int32_t *samples, size_t n, int32_t gain_fixed)
{
	int32_t chunk[GAIN_CHUNK] __aligned(8);
	uint32_t gf = (uint32_t)gain_fixed;
	int32_t scale_q31 = 0;
	int32_t shift = 0;
	bool shift_only;
	int32_t e;

	if (n == 0U) {
		return;
	}

	if (gain_fixed <= 0) {
		(void)memset(samples, 0, n * sizeof(int32_t));
		return;
	}

	e = (int32_t)(31U - (uint32_t)__builtin_clz(gf)) - GAIN_FRAC_BITS + 1;
	shift_only = IS_POWER_OF_TWO(gf) && e >= 1;

	if (shift_only) {
		shift = e - 1;
		if (shift == 0) {
			/* Unity */
			return;
		}
	} else if (e <= 0) {
		/* G < 2^16: G * 2^15 < 2^31 */
		scale_q31 = (int32_t)(gf << 15);
	} else {
		/* G < 2^(e + 16): G * 2^(15 - e) < 2^31 */
		scale_q31 = (int32_t)(gf << (15 - e));
		shift = e;
	}

	for (size_t i = 0U; i < n; i += GAIN_CHUNK) {
		size_t len = MIN(GAIN_CHUNK, n - i);

		if (shift_only) {
			(void)memcpy(chunk, &samples[i], len * sizeof(int32_t));
		} else {
			gain_scale(chunk, &samples[i], scale_q31, len);
		}

		if (shift != 0) {
			gain_shift(&samples[i], chunk, shift, len);
		} else {
			(void)memcpy(&samples[i], chunk, len * sizeof(int32_t));
		}
	}
}
