/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Audio adapter of the pipeline server.
 * @ingroup mpipe_aud_pipeline_server
 */

#ifndef ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_PIPELINE_SERVER_H_
#define ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_PIPELINE_SERVER_H_

/**
 * @defgroup mpipe_aud_pipeline_server Pipeline server
 * @ingroup mpipe_aud
 * @brief Serve an audio pipeline to an audio transform client on another core.
 *
 * The server side of the hooks of the audio transform client, answered with
 * a @ref mpipe_pipeline_server. The client speaks struct audio_caps; these
 * functions translate it from and to the capabilities the served pipeline
 * negotiates with. They carry no transport: a transport binding receives the
 * client's calls and invokes them. The processing, state and end-of-stream
 * calls need no translation and go to the pipeline server directly.
 *
 * @{
 */

#include <stdint.h>

#include <zephyr/audio/audio_caps.h>

#include <zephyr/mpipe/mpipe_pad.h>
#include <zephyr/mpipe/aud/mpipe_aud_rpc.h>
#include <zephyr/mpipe/utils/mpipe_pipeline_server.h>

/**
 * @brief What the client's buffers must satisfy
 *
 * @param server The pipeline server.
 * @param direction MPIPE_PAD_SINK for the input buffers, MPIPE_PAD_SRC for the output ones.
 * @param[out] min_buffers Number of buffers the server uses at once.
 * @param[out] buf_align Alignment of the buffers in bytes.
 *
 * @retval 0 Success.
 */
int mpipe_aud_pipeline_server_get_buf_caps(struct mpipe_pipeline_server *server,
					   enum mpipe_pad_direction direction, uint8_t *min_buffers,
					   uint16_t *buf_align);

/**
 * @brief One audio capability of the pipeline's entry or exit
 *
 * A field the pipeline does not constrain is reported as every value
 * struct audio_caps can express.
 *
 * @param server The pipeline server.
 * @param direction MPIPE_PAD_SINK for the entry, MPIPE_PAD_SRC for the exit.
 * @param ind Zero-based index of the capability.
 * @param[out] caps Storage for the capability.
 *
 * @retval 0 Success.
 * @retval -ENOENT Past the last capability
 * @retval -ENOTSUP The pipeline states no audio format there, or has no such side
 */
int mpipe_aud_pipeline_server_get_format_caps(struct mpipe_pipeline_server *server,
					      enum mpipe_pad_direction direction, uint8_t ind,
					      struct audio_caps *caps);

/**
 * @brief Apply the client's format at the entry or at the exit
 *
 * The pipeline negotiates once it has the formats it needs, see
 * @ref mpipe_pipeline_server_set_caps.
 *
 * @param server The pipeline server.
 * @param[in,out] fmt The format, at the entry (@ref MPIPE_PAD_SINK) or at the
 *                exit (@ref MPIPE_PAD_SRC). Its size is set to the bytes of
 *                one block of that format, rounded up to the alignment of
 *                the buffers.
 *
 * @retval 0 Success.
 * @retval -EINVAL The direction is neither entry nor exit, the format is not
 *         an audio one, or the sample rate, bit width or channel count is 0
 * @retval -ENOTSUP The block size of the format is unknown
 * @return Any negative errno of @ref mpipe_pipeline_server_set_caps
 */
int mpipe_aud_pipeline_server_set_format(struct mpipe_pipeline_server *server,
					 struct mpipe_aud_format *fmt);

/**
 * @brief Cross an audio capability over the pipeline
 *
 * See @ref mpipe_pipeline_server_transform_caps. @p caps is crossed with
 * its first sample rate and bit width.
 *
 * @param server The pipeline server.
 * @param direction The side to produce capabilities for.
 * @param ind Zero-based index of the answer.
 * @param caps The capability to cross.
 * @param[out] other_caps Storage for the answer.
 *
 * @retval 0 Success.
 * @retval -ENOENT Past the last answer
 * @retval -ENOTSUP The pipeline has no application sink
 */
int mpipe_aud_pipeline_server_transform_cap(struct mpipe_pipeline_server *server,
					    enum mpipe_pad_direction direction, uint16_t ind,
					    const struct audio_caps *caps,
					    struct audio_caps *other_caps);

/** @} */

#endif /* ZEPHYR_INCLUDE_MPIPE_AUD_MPIPE_AUD_PIPELINE_SERVER_H_ */
