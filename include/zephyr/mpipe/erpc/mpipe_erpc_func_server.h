/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief A function server over eRPC, for a Zephyr application without the
 *        Multimedia Pipeline.
 */

#ifndef ZEPHYR_INCLUDE_MPIPE_ERPC_MPIPE_ERPC_FUNC_SERVER_H_
#define ZEPHYR_INCLUDE_MPIPE_ERPC_MPIPE_ERPC_FUNC_SERVER_H_

#include <zephyr/device.h>

#include <zephyr/mpipe/erpc/mpipe_func_server.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @addtogroup mpipe_func_server
 * @{
 */

/**
 * @brief Serve a function server to the client elements of another core.
 *
 * Creates an eRPC server on an endpoint of the IPC service and answers the
 * calls of the client elements that use this endpoint with the functions of
 * @p server. The calling thread serves them, one call at a time, and sleeps
 * between two calls. The call first waits for a client element to bind the
 * endpoint, for as long as it takes.
 *
 * Functions that must work at the same time take a function server, an
 * endpoint and a thread each.
 *
 * The application does not enable the Multimedia Pipeline. It adds this code
 * in its @c CMakeLists.txt, with the number of endpoints it serves and
 * @c VID when its functions are video functions:
 *
 * @code{.cmake}
 * include(${ZEPHYR_BASE}/subsys/mpipe/erpc/mpipe_erpc.cmake)
 * mpipe_erpc_function_server(app VID SERVERS 1)
 * @endcode
 *
 * and enables eRPC with its IPC service transport (@kconfig{CONFIG_ERPC},
 * @kconfig{CONFIG_ERPC_TRANSPORT_IPC_SERVICE}). With the static allocation
 * policy of eRPC, @kconfig{CONFIG_ERPC_CODEC_COUNT} is at least the number of
 * endpoints.
 *
 * @param server The function server, initialized with
 *               mpipe_func_server_init(). It must remain valid.
 * @param ipc The IPC service instance that links to the core of the client
 *            elements, or NULL for the one of the @c erpc-ipc devicetree
 *            alias.
 * @param ept_name Name of the endpoint, the one the client elements use.
 *
 * @retval -ENODEV @p ipc is NULL and the devicetree has no @c erpc-ipc alias
 * @retval -ENOMEM No eRPC server is left for the endpoint, or the transport
 *         could not be initialized
 * @retval -EIO The transport failed; the function does not return otherwise.
 */
int mpipe_erpc_func_server_run(struct mpipe_func_server *server, const struct device *ipc,
			       const char *ept_name);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_INCLUDE_MPIPE_ERPC_MPIPE_ERPC_FUNC_SERVER_H_ */
