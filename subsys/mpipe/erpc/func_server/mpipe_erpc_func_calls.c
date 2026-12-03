/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * This file builds for a core that does not run Zephyr: it takes the headers
 * of the C library, of the function server and those erpcgen generates.
 */

#include <zephyr/mpipe/erpc/mpipe_func_server.h>

#include "mpipe_erpc_func_calls.h"
#include "mpipe_stream_common.h"

/* The function server names what crosses the wire with the values of the interface */
_Static_assert((int)MPIPE_FUNC_PAD_SRC == (int)MPIPE_RPC_PAD_SRC, "pad direction");
_Static_assert((int)MPIPE_FUNC_PAD_SINK == (int)MPIPE_RPC_PAD_SINK, "pad direction");
_Static_assert((int)MPIPE_FUNC_STATE_CHANGE_READY_TO_PAUSED ==
		       (int)MPIPE_RPC_STATE_CHANGE_READY_TO_PAUSED,
	       "state transition");
_Static_assert((int)MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_READY ==
		       (int)MPIPE_RPC_STATE_CHANGE_PAUSED_TO_READY,
	       "state transition");
_Static_assert((int)MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_PLAYING ==
		       (int)MPIPE_RPC_STATE_CHANGE_PAUSED_TO_PLAYING,
	       "state transition");
_Static_assert((int)MPIPE_FUNC_STATE_CHANGE_PLAYING_TO_PAUSED ==
		       (int)MPIPE_RPC_STATE_CHANGE_PLAYING_TO_PAUSED,
	       "state transition");

int32_t mpipe_erpc_func_calls_open(void *ctx, uint32_t function, uint32_t *instance)
{
	return mpipe_func_server_open(ctx, function, instance);
}

int32_t mpipe_erpc_func_calls_process(void *ctx, uint32_t instance, uint32_t in_buf, uint32_t in_sz,
				      uint32_t out_buf, uint32_t out_cap, uint32_t *out_sz)
{
	/* The buffers cross as the addresses the two cores share */
	return mpipe_func_server_process(ctx, instance, (uintptr_t)in_buf, in_sz,
					 (uintptr_t)out_buf, out_cap, out_sz);
}

int32_t mpipe_erpc_func_calls_set_state(void *ctx, uint32_t instance, uint8_t transition)
{
	return mpipe_func_server_set_state(ctx, instance, transition);
}

int32_t mpipe_erpc_func_calls_eos(void *ctx, uint32_t instance)
{
	return mpipe_func_server_eos(ctx, instance);
}
