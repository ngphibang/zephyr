/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief A function server behind the C setup of eRPC, for a core without
 *        Zephyr.
 */

#ifndef ZEPHYR_INCLUDE_MPIPE_ERPC_MPIPE_ERPC_FUNC_C_SERVER_H_
#define ZEPHYR_INCLUDE_MPIPE_ERPC_MPIPE_ERPC_FUNC_C_SERVER_H_

#include <zephyr/mpipe/erpc/mpipe_func_server.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @addtogroup mpipe_func_server
 * @{
 */

/**
 * @brief Give the eRPC server of the application its function server.
 *
 * For an application that sets its eRPC server up with the C functions of
 * eRPC, as a core that does not run Zephyr does. The code erpcgen generates
 * for such a server calls one global function for each call of the
 * interfaces, <tt>mpipe_stream_open()</tt> and the others. This code defines
 * them, and answers each with the function server given here.
 *
 * The application still does what belongs to its core:
 *
 * - it sets @ref mpipe_func_server.invalidate and
 *   @ref mpipe_func_server.flush when the memory of the buffers goes through a
 *   data cache on this core;
 * - it creates the transport and the server of eRPC, and adds the services
 *   erpcgen generates, <tt>create_MpipeStream_service()</tt> and, for video
 *   functions, <tt>create_MpipeVidFormat_service()</tt>;
 * - it polls the server.
 *
 * The C setup of eRPC holds one server of each interface, so an application
 * has one function server here, on one endpoint.
 *
 * On Zephyr this code is added to the application with the @c C_SETUP option
 * of the CMake function:
 *
 * @code{.cmake}
 * include(${ZEPHYR_BASE}/subsys/mpipe/erpc/mpipe_erpc.cmake)
 * mpipe_erpc_function_server(app VID C_SETUP)
 * @endcode
 *
 * A Zephyr application has no need of it but to try the code a core without
 * Zephyr runs: mpipe_erpc_func_server_run() does all of the above.
 *
 * @param server The function server, initialized with
 *               mpipe_func_server_init(). It must remain valid.
 */
void mpipe_erpc_func_c_server_bind(struct mpipe_func_server *server);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_INCLUDE_MPIPE_ERPC_MPIPE_ERPC_FUNC_C_SERVER_H_ */
