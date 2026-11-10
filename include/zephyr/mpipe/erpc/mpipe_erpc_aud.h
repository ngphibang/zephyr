/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Audio side of the eRPC backend.
 * @ingroup mpipe_erpc
 */

#ifndef ZEPHYR_INCLUDE_MPIPE_ERPC_MPIPE_ERPC_AUD_H_
#define ZEPHYR_INCLUDE_MPIPE_ERPC_MPIPE_ERPC_AUD_H_

/**
 * @addtogroup mpipe_erpc
 * @{
 */

#include <zephyr/device.h>

#include <zephyr/mpipe/aud/mpipe_aud_rpc.h>

/**
 * @brief Get an eRPC channel for an audio transform client element
 *
 * Gives the channel of mpipe_erpc_channel_get() together with the audio
 * calls over eRPC, for mpipe_aud_transform_client_init(). Each client
 * element takes a channel of its own.
 *
 * Available with @kconfig{CONFIG_MPIPE_ERPC_AUD}.
 *
 * @param ipc The IPC service instance that links to the core of the server, or
 *            NULL for the one of the @c erpc-ipc devicetree alias.
 * @param ept_name Name of the IPC service endpoint, the one the server
 *                 registers. The string must remain valid.
 * @param function What the element runs on the server, a number the server
 *                 defines. A pipeline server gives function @c n to the n-th
 *                 pipeline of its endpoint.
 * @param[out] aud_channel The audio channel.
 *
 * @retval 0 Success
 * @retval -ENOMEM No eRPC channel or endpoint is left
 */
int mpipe_erpc_aud_channel_get(const struct device *ipc, const char *ept_name, uint32_t function,
			       struct mpipe_aud_rpc_channel *aud_channel);

struct mpipe_pipeline_server;
struct mpipe_object;

/**
 * @brief Where a property of the audio clients goes on the server
 *
 * A client sets a property by its key on the wire, an
 * @ref mpipe_aud_remote_prop value. Property keys are only unique within
 * one element, so the application names the element of the served pipeline
 * that takes each one, and the key of that element.
 */
struct mpipe_erpc_aud_prop {
	/** Instance of the endpoint the property is for, the index of its pipeline server */
	uint32_t instance;
	/** Key on the wire, an @ref mpipe_aud_remote_prop value */
	uint32_t key;
	/** Element of the served pipeline that takes it */
	struct mpipe_object *object;
	/** Property key of that element, which takes an int */
	uint32_t prop;
	/** Smallest value accepted */
	int32_t min;
	/** Largest value accepted */
	int32_t max;
};

/**
 * @brief Give the properties the audio clients may set and read
 *
 * Call before mpipe_erpc_aud_server_run(). A key the table does not name is
 * refused with -ENOTSUP.
 *
 * Available with @kconfig{CONFIG_MPIPE_ERPC_AUD_SERVER}.
 *
 * @param props The table, which must remain valid.
 * @param num_props Number of entries.
 */
void mpipe_erpc_aud_server_set_props(const struct mpipe_erpc_aud_prop *props, size_t num_props);

/**
 * @brief Serve pipelines to the audio transform clients of another core
 *
 * Registers the endpoint, waits for a client element to bind it and answers
 * the calls with the pipeline servers until the transport fails: those of
 * every client element, and the audio ones of mpipe_aud_format.erpc and
 * mpipe_aud_property.erpc with the audio adapter of the pipeline server. A
 * client element opens function @c n of the endpoint to reach
 * @p servers[n]. The calling thread becomes the
 * streaming thread of the served pipelines: give it the stack and the
 * priority that work needs.
 *
 * The pipelines of one call are served one at a time. Pipelines that must
 * work at the same time are served from a thread and on an endpoint each, up
 * to @kconfig{CONFIG_MPIPE_ERPC_SERVERS_NUM} calls.
 *
 * Available with @kconfig{CONFIG_MPIPE_ERPC_AUD_SERVER}.
 *
 * @param servers The pipeline servers, initialized. The array must remain
 *                valid.
 * @param num_servers Number of pipeline servers.
 * @param ipc The IPC service instance that links to the core of the client
 *            elements, or NULL for the one of the @c erpc-ipc devicetree
 *            alias.
 * @param ept_name Name of the IPC service endpoint, the one the client
 *                 elements use. The string must remain valid.
 *
 * @retval -ENOMEM Every audio service is taken
 * @retval -EIO The transport could not be brought up, or failed
 */
int mpipe_erpc_aud_server_run(struct mpipe_pipeline_server *const *servers, uint32_t num_servers,
			      const struct device *ipc, const char *ept_name);

/** @} */

#endif /* ZEPHYR_INCLUDE_MPIPE_ERPC_MPIPE_ERPC_AUD_H_ */
