/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The eRPC objects of the audio interfaces, which are C++ objects, behind
 * functions the C code calls.
 */

#ifndef ZEPHYR_SUBSYS_MPIPE_ERPC_AUD_MPIPE_ERPC_AUD_OBJECTS_H_
#define ZEPHYR_SUBSYS_MPIPE_ERPC_AUD_MPIPE_ERPC_AUD_OBJECTS_H_

#include <stdint.h>

#include "erpc_client_setup.h"
#include "mpipe_aud_format_common.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The calls of the audio transform interface, made through the client of a channel */
int32_t mpipe_erpc_aud_objects_get_buf_caps(erpc_client_t client, uint32_t instance,
					    uint8_t direction, uint8_t *min_buffers,
					    uint16_t *buf_align);
int32_t mpipe_erpc_aud_objects_get_format_caps(erpc_client_t client, uint32_t instance,
					       uint8_t direction, uint8_t ind,
					       mpipe_rpc_aud_caps *caps);
int32_t mpipe_erpc_aud_objects_set(erpc_client_t client, uint32_t instance,
				   mpipe_rpc_aud_format *fmt);
int32_t mpipe_erpc_aud_objects_transform_cap(erpc_client_t client, uint32_t instance,
					     uint8_t direction, uint16_t ind,
					     const mpipe_rpc_aud_caps *caps,
					     mpipe_rpc_aud_caps *other_caps);
int32_t mpipe_erpc_aud_objects_set_property(erpc_client_t client, uint32_t instance,
					    uint32_t key, int32_t value);
int32_t mpipe_erpc_aud_objects_get_property(erpc_client_t client, uint32_t instance,
					    uint32_t key, int32_t *value);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_SUBSYS_MPIPE_ERPC_AUD_MPIPE_ERPC_AUD_OBJECTS_H_ */
