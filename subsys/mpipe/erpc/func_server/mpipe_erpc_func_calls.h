/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The calls of the eRPC interfaces of the client elements, answered by a
 * function server: the types of the wire converted to its own. The context of
 * each call is the function server, a struct mpipe_func_server pointer.
 *
 * These functions take the headers of the C library, of the function server
 * and those erpcgen generates, nothing of Zephyr.
 */

#ifndef ZEPHYR_SUBSYS_MPIPE_ERPC_FUNC_SERVER_MPIPE_ERPC_FUNC_CALLS_H_
#define ZEPHYR_SUBSYS_MPIPE_ERPC_FUNC_SERVER_MPIPE_ERPC_FUNC_CALLS_H_

#include <stdint.h>

#if defined(MPIPE_ERPC_FUNC_SERVER_VID)
#include "mpipe_vid_format_common.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* The stream interface, mpipe_stream.erpc */
int32_t mpipe_erpc_func_calls_open(void *ctx, uint32_t function, uint32_t *instance);
int32_t mpipe_erpc_func_calls_process(void *ctx, uint32_t instance, uint32_t in_buf, uint32_t in_sz,
				      uint32_t out_buf, uint32_t out_cap, uint32_t *out_sz);
int32_t mpipe_erpc_func_calls_set_state(void *ctx, uint32_t instance, uint8_t transition);
int32_t mpipe_erpc_func_calls_eos(void *ctx, uint32_t instance);

#if defined(MPIPE_ERPC_FUNC_SERVER_VID)
/* The video format interface, mpipe_vid_format.erpc */
int32_t mpipe_erpc_func_calls_vid_get_buf_caps(void *ctx, uint32_t instance, uint8_t direction,
					       uint8_t *min_buffers, uint16_t *buf_align);
int32_t mpipe_erpc_func_calls_vid_get_caps(void *ctx, uint32_t instance, uint8_t direction,
					   uint8_t ind, mpipe_rpc_video_format_cap *vfc);
int32_t mpipe_erpc_func_calls_vid_set(void *ctx, uint32_t instance, mpipe_rpc_video_format *fmt);
int32_t mpipe_erpc_func_calls_vid_transform_cap(void *ctx, uint32_t instance, uint8_t direction,
						uint16_t ind, const mpipe_rpc_video_format_cap *vfc,
						mpipe_rpc_video_format_cap *other_vfc);
#endif /* MPIPE_ERPC_FUNC_SERVER_VID */

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_SUBSYS_MPIPE_ERPC_FUNC_SERVER_MPIPE_ERPC_FUNC_CALLS_H_ */
