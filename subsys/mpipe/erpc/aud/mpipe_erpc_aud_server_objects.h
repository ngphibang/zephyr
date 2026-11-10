/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The eRPC services of the audio interfaces, which are C++ objects, behind
 * functions the C code of the server calls.
 */

#ifndef ZEPHYR_SUBSYS_MPIPE_ERPC_AUD_MPIPE_ERPC_AUD_SERVER_OBJECTS_H_
#define ZEPHYR_SUBSYS_MPIPE_ERPC_AUD_MPIPE_ERPC_AUD_SERVER_OBJECTS_H_

#include <stdint.h>

#include "mpipe_aud_format_common.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Functions answering the calls of the audio format and property interfaces */
struct mpipe_erpc_aud_objects_handler {
	int32_t (*get_buf_caps)(void *ctx, uint32_t instance, uint8_t direction,
				uint8_t *min_buffers, uint16_t *buf_align);
	int32_t (*get_format_caps)(void *ctx, uint32_t instance, uint8_t direction, uint8_t ind,
				   mpipe_rpc_aud_caps *caps);
	int32_t (*set)(void *ctx, uint32_t instance, mpipe_rpc_aud_format *fmt);
	int32_t (*transform_cap)(void *ctx, uint32_t instance, uint8_t direction, uint16_t ind,
				 const mpipe_rpc_aud_caps *caps, mpipe_rpc_aud_caps *other_caps);
	int32_t (*set_property)(void *ctx, uint32_t instance, uint32_t key, int32_t value);
	int32_t (*get_property)(void *ctx, uint32_t instance, uint32_t key, int32_t *value);
};

/*
 * Create the services of the audio format and property interfaces for one
 * server, both answered by the handler. 0 on success, -ENOMEM when every
 * service is taken.
 */
int mpipe_erpc_aud_objects_service_create(const struct mpipe_erpc_aud_objects_handler *handler,
					  void *ctx, void **format_service, void **prop_service);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_SUBSYS_MPIPE_ERPC_AUD_MPIPE_ERPC_AUD_SERVER_OBJECTS_H_ */
