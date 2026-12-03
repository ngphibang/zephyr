/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The eRPC objects of the channels and of the servers. They are static: the
 * setup functions of eRPC hold one object of each kind, so they are not used
 * here.
 */

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>

extern "C" {
#include <zephyr/ipc/ipc_service.h>
}

#include "erpc_basic_codec.hpp"
#include "erpc_client_manager.h"
#include "erpc_crc16.hpp"
#include "erpc_ipc_service_zephyr_transport.hpp"
#include "erpc_manually_constructed.hpp"
#include "erpc_message_buffer.hpp"
#include "erpc_simple_server.hpp"

#include "mpipe_erpc_objects.h"
#include "mpipe_stream_client.hpp"
#include "mpipe_stream_server.hpp"

using namespace erpc;
using namespace erpcShim;

/* Time to wait for a transmit buffer of the IPC service */
#define TX_BUFFER_TIMEOUT K_MSEC(10)

/* Time a client waits for the answer of its server */
#if defined(CONFIG_MPIPE_ERPC) && (CONFIG_MPIPE_ERPC_CALL_TIMEOUT_MS > 0)
#define CALL_TIMEOUT K_MSEC(CONFIG_MPIPE_ERPC_CALL_TIMEOUT_MS)
#else
#define CALL_TIMEOUT K_FOREVER
#endif

namespace
{

/*
 * The transport of a client waits for the answer of its server for a bounded
 * time, and remembers that one did not come.
 */
class ipc_transport : public ZephyrIPCTransport
{
public:
	explicit ipc_transport(k_timeout_t rx_timeout)
		: ZephyrIPCTransport(), m_rx_timeout(rx_timeout), m_timed_out(false)
	{
	}

	virtual erpc_status_t receive(MessageBuffer *message) override
	{
		if (k_sem_take(&m_rx_sem, m_rx_timeout) != 0) {
			m_timed_out = true;
			return kErpcStatus_Timeout;
		}

		/* A message is there: the transport takes it without waiting */
		k_sem_give(&m_rx_sem);

		return ZephyrIPCTransport::receive(message);
	}

	bool timedOut(void) const { return m_timed_out; }

private:
	k_timeout_t m_rx_timeout;
	bool m_timed_out;
};

/* The messages are the buffers of the IPC service: nothing is copied */
class ipc_message_buffer_factory : public MessageBufferFactory
{
public:
	explicit ipc_message_buffer_factory(struct ipc_ept *ept) : m_ept(ept), m_tx(NULL) {}

	virtual MessageBuffer create(void) override
	{
		void *buf = NULL;
		uint32_t size = 0;

		(void)ipc_service_get_tx_buffer(m_ept, &buf, &size, TX_BUFFER_TIMEOUT);
		m_tx = buf;

		return MessageBuffer(reinterpret_cast<uint8_t *>(buf),
				     static_cast<uint16_t>(MIN(size, (uint32_t)UINT16_MAX)));
	}

	virtual void dispose(MessageBuffer *buf) override
	{
		void *data = reinterpret_cast<void *>(buf->get());

		if (data == NULL) {
			return;
		}

		/* A message that was not sent is still a transmit buffer */
		if (data == m_tx) {
			(void)ipc_service_drop_tx_buffer(m_ept, data);
			m_tx = NULL;
		} else {
			(void)ipc_service_release_rx_buffer(m_ept, data);
		}
	}

	virtual erpc_status_t prepareServerBufferForSend(MessageBuffer &message,
							 uint8_t reserveHeaderSize = 0) override
	{
		dispose(&message);
		message = create();
		if (message.get() == NULL) {
			return kErpcStatus_MemoryError;
		}

		message.setUsed(reserveHeaderSize);

		return kErpcStatus_Success;
	}

	/* The receive buffers come from the IPC service */
	virtual bool createServerBuffer(void) override { return false; }

private:
	struct ipc_ept *m_ept;
	/* The last transmit buffer handed out, sent or not */
	void *m_tx;
};

/* An endpoint and what eRPC needs to exchange messages on it */
struct ipc_link {
	ManuallyConstructed<ipc_transport> transport;
	ManuallyConstructed<Crc16> crc16;
	ManuallyConstructed<ipc_message_buffer_factory> factory;
};

/* Protects the claim of the objects below and the opening of the IPC instance */
K_MUTEX_DEFINE(objects_lock);

/* One factory serves every client and server: the codecs are those of eRPC */
ManuallyConstructed<BasicCodecFactory> codec_factory;

CodecFactory *get_codec_factory(void)
{
	(void)k_mutex_lock(&objects_lock, K_FOREVER);
	if (!codec_factory.isUsed()) {
		codec_factory.construct();
	}
	(void)k_mutex_unlock(&objects_lock);

	return codec_factory.get();
}

/*
 * The endpoints are registered from several threads and may share an instance:
 * it is opened under the lock, as an instance being opened by another thread
 * refuses the registration.
 */
int link_up(const struct device *ipc)
{
	int ret;

	if (ipc == NULL || !device_is_ready(ipc)) {
		return -ENODEV;
	}

	(void)k_mutex_lock(&objects_lock, K_FOREVER);
	ret = ipc_service_open_instance(ipc);
	(void)k_mutex_unlock(&objects_lock);

	return (ret == -EALREADY) ? 0 : ret;
}

bool ipc_link_open(struct ipc_link *link, const struct device *ipc, const char *ept_name,
		   uint32_t init_delay_ms, k_timeout_t rx_timeout)
{
	/* Up since the channel or the server was created, unless that failed then */
	if (link_up(ipc) != 0) {
		return false;
	}

	if (init_delay_ms > 0U) {
		k_sleep(K_MSEC(init_delay_ms));
	}

	link->transport.construct(rx_timeout);
	link->crc16.construct();
	link->transport->setCrc16(link->crc16.get());

	/* Returns once the other core has bound the endpoint */
	if (link->transport->init(ipc, ept_name) != kErpcStatus_Success) {
		return false;
	}

	link->factory.construct(link->transport->getEndpoint());

	return true;
}

#if defined(CONFIG_MPIPE_ERPC)
struct client_slot {
	struct ipc_link link;
	ManuallyConstructed<ClientManager> manager;
};

struct client_slot clients[CONFIG_MPIPE_ERPC_ENDPOINTS_NUM];
uint8_t clients_used;
#endif /* CONFIG_MPIPE_ERPC */

#if MPIPE_ERPC_OBJECTS_SERVERS_NUM > 0
/* Answers the stream interface with the functions of the C code */
class stream_handler : public MpipeStream_interface
{
public:
	stream_handler(const struct mpipe_erpc_objects_stream_handler *handler, void *ctx)
		: m_handler(handler), m_ctx(ctx)
	{
	}

	virtual int32_t mpipe_stream_open(uint32_t function, uint32_t *instance) override
	{
		return m_handler->open(m_ctx, function, instance);
	}

	virtual int32_t mpipe_stream_process(uint32_t instance, uint32_t in_buf, uint32_t in_sz,
					     uint32_t out_buf, uint32_t out_cap,
					     uint32_t *out_sz) override
	{
		return m_handler->process(m_ctx, instance, in_buf, in_sz, out_buf, out_cap, out_sz);
	}

	virtual int32_t mpipe_stream_set_state(uint32_t instance, uint8_t transition) override
	{
		return m_handler->set_state(m_ctx, instance, transition);
	}

	virtual int32_t mpipe_stream_eos(uint32_t instance) override
	{
		return m_handler->eos(m_ctx, instance);
	}

private:
	const struct mpipe_erpc_objects_stream_handler *m_handler;
	void *m_ctx;
};

struct server_slot {
	struct ipc_link link;
	ManuallyConstructed<SimpleServer> server;
	ManuallyConstructed<stream_handler> handler;
	ManuallyConstructed<MpipeStream_service> service;
};

struct server_slot servers[MPIPE_ERPC_OBJECTS_SERVERS_NUM];
uint8_t servers_used;
#endif /* MPIPE_ERPC_OBJECTS_SERVERS_NUM > 0 */

} /* namespace */

int mpipe_erpc_objects_link_up(const struct device *ipc)
{
	return link_up(ipc);
}

#if defined(CONFIG_MPIPE_ERPC)
erpc_client_t mpipe_erpc_objects_client_create(const struct device *ipc, const char *ept_name,
					       uint32_t init_delay_ms,
					       client_error_handler_t error_handler)
{
	struct client_slot *slot = NULL;

	(void)k_mutex_lock(&objects_lock, K_FOREVER);
	if (clients_used < ARRAY_SIZE(clients)) {
		slot = &clients[clients_used];
		clients_used++;
	}
	(void)k_mutex_unlock(&objects_lock);

	if (slot == NULL ||
	    !ipc_link_open(&slot->link, ipc, ept_name, init_delay_ms, CALL_TIMEOUT)) {
		return NULL;
	}

	slot->manager.construct();
	slot->manager->setTransport(slot->link.transport.get());
	slot->manager->setCodecFactory(get_codec_factory());
	slot->manager->setMessageBufferFactory(slot->link.factory.get());
	slot->manager->setErrorHandler(error_handler);

	return reinterpret_cast<erpc_client_t>(slot->manager.get());
}

bool mpipe_erpc_objects_client_timed_out(erpc_client_t client)
{
	Transport *transport = reinterpret_cast<ClientManager *>(client)->getTransport();

	return static_cast<ipc_transport *>(transport)->timedOut();
}

/*
 * A generated client object holds nothing but its client manager, so one is
 * built for the time of a call.
 */
int32_t mpipe_erpc_objects_stream_open(erpc_client_t client, uint32_t function,
				       uint32_t *instance)
{
	MpipeStream_client stream(reinterpret_cast<ClientManager *>(client));

	return stream.mpipe_stream_open(function, instance);
}

int32_t mpipe_erpc_objects_stream_process(erpc_client_t client, uint32_t instance,
					  uint32_t in_buf, uint32_t in_sz, uint32_t out_buf,
					  uint32_t out_cap, uint32_t *out_sz)
{
	MpipeStream_client stream(reinterpret_cast<ClientManager *>(client));

	return stream.mpipe_stream_process(instance, in_buf, in_sz, out_buf, out_cap, out_sz);
}

int32_t mpipe_erpc_objects_stream_set_state(erpc_client_t client, uint32_t instance,
					    uint8_t transition)
{
	MpipeStream_client stream(reinterpret_cast<ClientManager *>(client));

	return stream.mpipe_stream_set_state(instance, transition);
}

int32_t mpipe_erpc_objects_stream_eos(erpc_client_t client, uint32_t instance)
{
	MpipeStream_client stream(reinterpret_cast<ClientManager *>(client));

	return stream.mpipe_stream_eos(instance);
}
#endif /* CONFIG_MPIPE_ERPC */

#if MPIPE_ERPC_OBJECTS_SERVERS_NUM > 0
erpc_server_t
mpipe_erpc_objects_server_create(const struct device *ipc, const char *ept_name,
				 const struct mpipe_erpc_objects_stream_handler *handler, void *ctx)
{
	struct server_slot *slot = NULL;

	(void)k_mutex_lock(&objects_lock, K_FOREVER);
	if (servers_used < ARRAY_SIZE(servers)) {
		slot = &servers[servers_used];
		servers_used++;
	}
	(void)k_mutex_unlock(&objects_lock);

	/* A server waits for its next call for as long as it takes */
	if (slot == NULL || !ipc_link_open(&slot->link, ipc, ept_name, 0U, K_FOREVER)) {
		return NULL;
	}

	slot->server.construct();
	slot->server->setTransport(slot->link.transport.get());
	slot->server->setCodecFactory(get_codec_factory());
	slot->server->setMessageBufferFactory(slot->link.factory.get());

	slot->handler.construct(handler, ctx);
	slot->service.construct(slot->handler.get());
	slot->server->addService(slot->service.get());

	return reinterpret_cast<erpc_server_t>(slot->server.get());
}

void mpipe_erpc_objects_server_add_service(erpc_server_t server, void *service)
{
	reinterpret_cast<SimpleServer *>(server)->addService(static_cast<Service *>(service));
}

erpc_status_t mpipe_erpc_objects_server_run(erpc_server_t server)
{
	return reinterpret_cast<SimpleServer *>(server)->run();
}
#endif /* MPIPE_ERPC_OBJECTS_SERVERS_NUM > 0 */
