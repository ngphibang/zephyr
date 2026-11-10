/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include "erpc_manually_constructed.hpp"

#include "mpipe_aud_property_server.hpp"
#include "mpipe_aud_format_server.hpp"
#include "mpipe_erpc_aud_server_objects.h"

using namespace erpc;
using namespace erpcShim;

namespace
{

/* Answers the audio format interface with the functions of the C code */
class aud_handler : public MpipeAudFormat_interface
{
public:
	aud_handler(const struct mpipe_erpc_aud_objects_handler *handler, void *ctx)
		: m_handler(handler), m_ctx(ctx)
	{
	}

	virtual int32_t mpipe_aud_format_get_buf_caps(uint32_t instance, uint8_t direction,
							 uint8_t *min_buffers,
							 uint16_t *buf_align) override
	{
		return m_handler->get_buf_caps(m_ctx, instance, direction, min_buffers,
					       buf_align);
	}

	virtual int32_t mpipe_aud_format_get_caps(uint32_t instance, uint8_t direction,
							    uint8_t ind,
							    mpipe_rpc_aud_caps caps[1]) override
	{
		return m_handler->get_format_caps(m_ctx, instance, direction, ind, caps);
	}

	virtual int32_t mpipe_aud_format_set(uint32_t instance,
						       mpipe_rpc_aud_format fmt[1]) override
	{
		return m_handler->set(m_ctx, instance, fmt);
	}

	virtual int32_t
	mpipe_aud_format_transform_cap(uint32_t instance, uint8_t direction, uint16_t ind,
					  const mpipe_rpc_aud_caps caps[1],
					  mpipe_rpc_aud_caps other_caps[1]) override
	{
		return m_handler->transform_cap(m_ctx, instance, direction, ind, caps, other_caps);
	}

private:
	const struct mpipe_erpc_aud_objects_handler *m_handler;
	void *m_ctx;
};

/* Answers the audio property interface with the functions of the C code */
class prop_handler : public MpipeAudProperty_interface
{
public:
	prop_handler(const struct mpipe_erpc_aud_objects_handler *handler, void *ctx)
		: m_handler(handler), m_ctx(ctx)
	{
	}

	virtual int32_t mpipe_aud_property_set(uint32_t instance, uint32_t key,
					       int32_t value) override
	{
		return m_handler->set_property(m_ctx, instance, key, value);
	}

	virtual int32_t mpipe_aud_property_get(uint32_t instance, uint32_t key,
					       int32_t *value) override
	{
		return m_handler->get_property(m_ctx, instance, key, value);
	}

private:
	const struct mpipe_erpc_aud_objects_handler *m_handler;
	void *m_ctx;
};

/* One for each eRPC server */
struct service_slot {
	ManuallyConstructed<aud_handler> handler;
	ManuallyConstructed<MpipeAudFormat_service> service;
	ManuallyConstructed<prop_handler> prop;
	ManuallyConstructed<MpipeAudProperty_service> prop_service;
};

struct service_slot services[CONFIG_MPIPE_ERPC_SERVERS_NUM];
atomic_t services_used;

} /* namespace */

int mpipe_erpc_aud_objects_service_create(const struct mpipe_erpc_aud_objects_handler *handler,
					  void *ctx, void **format_service, void **prop_service)
{
	atomic_val_t index = atomic_inc(&services_used);
	struct service_slot *slot;

	if (index >= static_cast<atomic_val_t>(ARRAY_SIZE(services))) {
		return -ENOMEM;
	}

	slot = &services[index];
	slot->handler.construct(handler, ctx);
	slot->service.construct(slot->handler.get());
	slot->prop.construct(handler, ctx);
	slot->prop_service.construct(slot->prop.get());

	*format_service = static_cast<Service *>(slot->service.get());
	*prop_service = static_cast<Service *>(slot->prop_service.get());

	return 0;
}
