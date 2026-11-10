/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "erpc_client_manager.h"

#include "mpipe_aud_property_client.hpp"
#include "mpipe_aud_format_client.hpp"
#include "mpipe_erpc_aud_objects.h"

using namespace erpc;
using namespace erpcShim;

/*
 * A generated client object holds nothing but its client manager, so one is
 * built for the time of a call.
 */
int32_t mpipe_erpc_aud_objects_get_buf_caps(erpc_client_t client, uint32_t instance,
					    uint8_t direction, uint8_t *min_buffers,
					    uint16_t *buf_align)
{
	MpipeAudFormat_client aud(reinterpret_cast<ClientManager *>(client));

	return aud.mpipe_aud_format_get_buf_caps(instance, direction, min_buffers, buf_align);
}

int32_t mpipe_erpc_aud_objects_get_format_caps(erpc_client_t client, uint32_t instance,
					       uint8_t direction, uint8_t ind,
					       mpipe_rpc_aud_caps *caps)
{
	MpipeAudFormat_client aud(reinterpret_cast<ClientManager *>(client));

	return aud.mpipe_aud_format_get_caps(instance, direction, ind, caps);
}

int32_t mpipe_erpc_aud_objects_set(erpc_client_t client, uint32_t instance,
				   mpipe_rpc_aud_format *fmt)
{
	MpipeAudFormat_client aud(reinterpret_cast<ClientManager *>(client));

	return aud.mpipe_aud_format_set(instance, fmt);
}

int32_t mpipe_erpc_aud_objects_transform_cap(erpc_client_t client, uint32_t instance,
					     uint8_t direction, uint16_t ind,
					     const mpipe_rpc_aud_caps *caps,
					     mpipe_rpc_aud_caps *other_caps)
{
	MpipeAudFormat_client aud(reinterpret_cast<ClientManager *>(client));

	return aud.mpipe_aud_format_transform_cap(instance, direction, ind, caps, other_caps);
}

int32_t mpipe_erpc_aud_objects_set_property(erpc_client_t client, uint32_t instance,
					    uint32_t key, int32_t value)
{
	MpipeAudProperty_client prop(reinterpret_cast<ClientManager *>(client));

	return prop.mpipe_aud_property_set(instance, key, value);
}

int32_t mpipe_erpc_aud_objects_get_property(erpc_client_t client, uint32_t instance,
					    uint32_t key, int32_t *value)
{
	MpipeAudProperty_client prop(reinterpret_cast<ClientManager *>(client));

	return prop.mpipe_aud_property_get(instance, key, value);
}
