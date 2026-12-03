/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The functions the code of erpcgen calls on a server set up with the C
 * functions of eRPC, answered by a function server.
 *
 * This file builds for a core that does not run Zephyr: it takes the headers
 * of the C library, of the function server and those erpcgen generates.
 */

#include <zephyr/mpipe/erpc/mpipe_erpc_func_c_server.h>

#include "c_mpipe_stream_server.h"
#include "mpipe_erpc_func_calls.h"
#if defined(MPIPE_ERPC_FUNC_SERVER_VID)
#include "c_mpipe_vid_format_server.h"
#endif

/* The C setup of eRPC has one server of each interface: one function server answers */
static struct mpipe_func_server *bound_server;

void mpipe_erpc_func_c_server_bind(struct mpipe_func_server *server)
{
	bound_server = server;
}

int32_t mpipe_stream_open(uint32_t function, uint32_t *instance)
{
	*instance = 0U;

	if (bound_server == NULL) {
		return -MPIPE_FUNC_ENOENT;
	}

	return mpipe_erpc_func_calls_open(bound_server, function, instance);
}

int32_t mpipe_stream_process(uint32_t instance, uint32_t in_buf, uint32_t in_sz, uint32_t out_buf,
			     uint32_t out_cap, uint32_t *out_sz)
{
	*out_sz = 0U;

	if (bound_server == NULL) {
		return -MPIPE_FUNC_EINVAL;
	}

	return mpipe_erpc_func_calls_process(bound_server, instance, in_buf, in_sz, out_buf,
					     out_cap, out_sz);
}

int32_t mpipe_stream_set_state(uint32_t instance, uint8_t transition)
{
	if (bound_server == NULL) {
		return -MPIPE_FUNC_EINVAL;
	}

	return mpipe_erpc_func_calls_set_state(bound_server, instance, transition);
}

int32_t mpipe_stream_eos(uint32_t instance)
{
	if (bound_server == NULL) {
		return -MPIPE_FUNC_EINVAL;
	}

	return mpipe_erpc_func_calls_eos(bound_server, instance);
}

#if defined(MPIPE_ERPC_FUNC_SERVER_VID)
int32_t mpipe_vid_format_get_buf_caps(uint32_t instance, uint8_t direction, uint8_t *min_buffers,
				      uint16_t *buf_align)
{
	if (bound_server == NULL) {
		return -MPIPE_FUNC_EINVAL;
	}

	return mpipe_erpc_func_calls_vid_get_buf_caps(bound_server, instance, direction,
						      min_buffers, buf_align);
}

int32_t mpipe_vid_format_get_caps(uint32_t instance, uint8_t direction, uint8_t ind,
				  mpipe_rpc_video_format_cap vfc[1])
{
	if (bound_server == NULL) {
		return -MPIPE_FUNC_EINVAL;
	}

	return mpipe_erpc_func_calls_vid_get_caps(bound_server, instance, direction, ind, vfc);
}

int32_t mpipe_vid_format_set(uint32_t instance, mpipe_rpc_video_format fmt[1])
{
	if (bound_server == NULL) {
		return -MPIPE_FUNC_EINVAL;
	}

	return mpipe_erpc_func_calls_vid_set(bound_server, instance, fmt);
}

int32_t mpipe_vid_format_transform_cap(uint32_t instance, uint8_t direction, uint16_t ind,
				       const mpipe_rpc_video_format_cap vfc[1],
				       mpipe_rpc_video_format_cap other_vfc[1])
{
	if (bound_server == NULL) {
		return -MPIPE_FUNC_EINVAL;
	}

	return mpipe_erpc_func_calls_vid_transform_cap(bound_server, instance, direction, ind, vfc,
						       other_vfc);
}
#endif /* MPIPE_ERPC_FUNC_SERVER_VID */
