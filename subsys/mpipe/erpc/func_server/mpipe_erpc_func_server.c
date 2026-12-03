/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>

#include <zephyr/cache.h>
#include <zephyr/kernel.h>
#include <zephyr/video/types.h>

#include <zephyr/mpipe/erpc/mpipe_erpc_func_server.h>

#include "mpipe_erpc_func_calls.h"
#include "mpipe_erpc_objects.h"
#if defined(MPIPE_ERPC_FUNC_SERVER_VID)
#include "mpipe_erpc_vid_objects.h"
#endif

/* The function server names the side of a format with the values of the video API */
BUILD_ASSERT((int)MPIPE_FUNC_VID_BUF_TYPE_INPUT == (int)VIDEO_BUF_TYPE_INPUT);
BUILD_ASSERT((int)MPIPE_FUNC_VID_BUF_TYPE_OUTPUT == (int)VIDEO_BUF_TYPE_OUTPUT);

/* The buffers live in memory the other core writes and reads: bypass this core's cache */
static void mpipe_erpc_func_server_invalidate(void *addr, uint32_t size)
{
	(void)sys_cache_data_invd_range(addr, size);
}

static void mpipe_erpc_func_server_flush(void *addr, uint32_t size)
{
	(void)sys_cache_data_flush_range(addr, size);
}

#if defined(MPIPE_ERPC_FUNC_SERVER_VID)
/* The video functions are also asked for their formats */
static int mpipe_erpc_func_server_add_vid(erpc_server_t erpc_server,
					  struct mpipe_func_server *server)
{
	static const struct mpipe_erpc_vid_objects_handler vid_handler = {
		.get_buf_caps = mpipe_erpc_func_calls_vid_get_buf_caps,
		.get_caps = mpipe_erpc_func_calls_vid_get_caps,
		.set = mpipe_erpc_func_calls_vid_set,
		.transform_cap = mpipe_erpc_func_calls_vid_transform_cap,
	};
	void *service = mpipe_erpc_vid_objects_service_create(&vid_handler, server);

	if (service == NULL) {
		return -ENOMEM;
	}

	mpipe_erpc_objects_server_add_service(erpc_server, service);

	return 0;
}
#endif

int mpipe_erpc_func_server_run(struct mpipe_func_server *server, const struct device *ipc,
			       const char *ept_name)
{
	static const struct mpipe_erpc_objects_stream_handler stream_handler = {
		.open = mpipe_erpc_func_calls_open,
		.process = mpipe_erpc_func_calls_process,
		.set_state = mpipe_erpc_func_calls_set_state,
		.eos = mpipe_erpc_func_calls_eos,
	};
	erpc_server_t erpc_server;

	__ASSERT_NO_MSG(server != NULL);
	__ASSERT_NO_MSG(ept_name != NULL);

	if (ipc == NULL) {
		ipc = MPIPE_ERPC_OBJECTS_DEFAULT_IPC;
	}

	if (ipc == NULL) {
		return -ENODEV;
	}

	server->invalidate = mpipe_erpc_func_server_invalidate;
	server->flush = mpipe_erpc_func_server_flush;

	/* Returns once a client element has bound the endpoint */
	erpc_server = mpipe_erpc_objects_server_create(ipc, ept_name, &stream_handler, server);
	if (erpc_server == NULL) {
		return -ENOMEM;
	}

#if defined(MPIPE_ERPC_FUNC_SERVER_VID)
	if (mpipe_erpc_func_server_add_vid(erpc_server, server) != 0) {
		return -ENOMEM;
	}
#endif

	/* The thread sleeps between two calls */
	(void)mpipe_erpc_objects_server_run(erpc_server);

	return -EIO;
}
