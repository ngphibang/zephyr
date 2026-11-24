/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The Cadence NatureDSP library for HiFi4, as the audio elements use it. The
 * library is not part of the tree: the build takes it from NATUREDSP_DIR.
 * These functions are built with CONFIG_MPIPE_AUD_DSP_LIBRARY_NATUREDSP only,
 * and the elements call them behind IS_ENABLED() of that symbol.
 */

#ifndef ZEPHYR_SUBSYS_MPIPE_AUD_NATUREDSP_MPIPE_AUD_NATUREDSP_H_
#define ZEPHYR_SUBSYS_MPIPE_AUD_NATUREDSP_MPIPE_AUD_NATUREDSP_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Prepare the FFT once: twiddle tables, and a check of each length against a
 * known spectrum. Later calls do nothing. The work memory is shared: the
 * caller serializes the transforms.
 *
 * Returns 0, or a negative errno when no length is usable.
 */
int mpipe_aud_naturedsp_fft_init(void);

/* True when the library transforms blocks of n samples */
bool mpipe_aud_naturedsp_fft_size_ok(uint32_t n);

/*
 * Transform n samples of one channel of pcm, read stride samples apart. bins
 * receives n / 2 + 1 pairs of real and imaginary parts: the plain DFT of the
 * samples mapped to [-1, 1), with no window and no overlap.
 */
void mpipe_aud_naturedsp_fft_forward(uint32_t n, const int32_t *pcm, uint32_t stride,
				     float *bins);

/*
 * Transform n / 2 + 1 pairs of bins back to n samples of one channel,
 * clamped to the 32-bit range and written stride samples apart in pcm.
 */
void mpipe_aud_naturedsp_fft_inverse(uint32_t n, const float *bins, int32_t *pcm,
				     uint32_t stride);

#endif /* ZEPHYR_SUBSYS_MPIPE_AUD_NATUREDSP_MPIPE_AUD_NATUREDSP_H_ */
