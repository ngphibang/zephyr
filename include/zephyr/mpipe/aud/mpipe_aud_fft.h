/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Audio FFT and inverse FFT elements header file.
 * @ingroup mpipe_aud_fft_elements
 */

#ifndef ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_FFT_H_
#define ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_FFT_H_

/**
 * @defgroup mpipe_aud_fft_elements FFT
 * @ingroup mpipe_aud
 * @brief Audio FFT and inverse FFT transform elements.
 *
 * The fft element turns each channel of a block of 32-bit interleaved PCM
 * into its spectrum (@ref MPIPE_MEDIA_AUDIO_FFT), with no window and no
 * overlap: the block length is the FFT length, a power of two. The ifft
 * element turns the spectra of one or two channels back into a 32-bit
 * stereo PCM block: each channel to its own side, a single channel to both.
 * The transform is a radix-2 FFT in C, for any core, or the FFT of the Cadence
 * NatureDSP library on the HiFi4 (MPIPE_AUD_DSP_LIBRARY Kconfig choice).
 * @{
 */

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/mpipe/aud/mpipe_aud_transform.h>

/**
 * @brief Audio FFT or inverse FFT element
 */
struct mpipe_aud_fft {
	/** Audio block transform base: its samples are the FFT length */
	struct mpipe_aud_transform base;
	/** True for the inverse transform */
	bool inverse;
};

/**
 * @brief Initialize an FFT element.
 *
 * @param fft Pointer to the element to initialize.
 * @param id Unique element identifier.
 *
 * @retval 0 Success.
 * @retval -ENODEV The DSP library has no usable FFT length.
 */
int mpipe_aud_fft_init(struct mpipe_aud_fft *fft, uint8_t id);

/**
 * @brief Initialize an inverse FFT element.
 *
 * @param fft Pointer to the element to initialize.
 * @param id Unique element identifier.
 *
 * @retval 0 Success.
 * @retval -ENODEV The DSP library has no usable FFT length.
 */
int mpipe_aud_ifft_init(struct mpipe_aud_fft *fft, uint8_t id);

/** @} */

#endif /* ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_FFT_H_ */
