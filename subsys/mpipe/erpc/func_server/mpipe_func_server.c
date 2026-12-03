/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * This file builds for a core that does not run Zephyr: it takes nothing but
 * the headers of the C library and its own.
 */

#include <zephyr/mpipe/erpc/mpipe_func_server.h>

void mpipe_func_server_init(struct mpipe_func_server *server, const struct mpipe_func *functions,
			    uint32_t num_functions, struct mpipe_func_instance *instances,
			    uint32_t num_instances)
{
	server->functions = functions;
	server->num_functions = num_functions;
	server->instances = instances;
	server->num_instances = num_instances;
	server->invalidate = NULL;
	server->flush = NULL;

	for (uint32_t i = 0; i < num_instances; i++) {
		instances[i].func = NULL;
	}
}

int mpipe_func_server_open(struct mpipe_func_server *server, uint32_t function, uint32_t *instance)
{
	static const struct mpipe_func_instance cleared;
	const struct mpipe_func *func;
	struct mpipe_func_instance *inst = NULL;
	uint32_t opened = 0;
	int ret;

	*instance = 0U;

	if (function >= server->num_functions || server->functions[function].process == NULL) {
		return -MPIPE_FUNC_ENOENT;
	}

	func = &server->functions[function];

	for (uint32_t i = 0; i < server->num_instances; i++) {
		if (server->instances[i].func == func) {
			opened++;
		} else if (server->instances[i].func == NULL && inst == NULL) {
			inst = &server->instances[i];
			*instance = i;
		} else {
			/* An instance of another function */
		}
	}

	if (inst == NULL || (func->max_instances != 0U && opened >= func->max_instances)) {
		*instance = 0U;
		return -MPIPE_FUNC_EBUSY;
	}

	*inst = cleared;
	inst->func = func;

	if (func->open != NULL) {
		ret = func->open(inst);
		if (ret != 0) {
			inst->func = NULL;
			*instance = 0U;
			return ret;
		}
	}

	return 0;
}

struct mpipe_func_instance *mpipe_func_server_get_instance(struct mpipe_func_server *server,
							   uint32_t instance)
{
	if (instance >= server->num_instances || server->instances[instance].func == NULL) {
		return NULL;
	}

	return &server->instances[instance];
}

int mpipe_func_server_process(struct mpipe_func_server *server, uint32_t instance, uintptr_t in_buf,
			      uint32_t in_size, uintptr_t out_buf, uint32_t out_capacity,
			      uint32_t *out_size)
{
	struct mpipe_func_instance *inst = mpipe_func_server_get_instance(server, instance);
	uint32_t used = 0;
	int ret;

	if (out_size != NULL) {
		*out_size = 0U;
	}

	if (inst == NULL || (in_buf == 0U && out_buf == 0U)) {
		return -MPIPE_FUNC_EINVAL;
	}

	/* A buffer too small for the format the client element applied */
	if (out_buf != 0U && out_capacity < inst->vid_out.size) {
		return -MPIPE_FUNC_EINVAL;
	}

	/* The other core wrote the input: this core must not read an older copy */
	if (in_buf != 0U && server->invalidate != NULL) {
		server->invalidate((void *)in_buf, in_size);
	}

	ret = inst->func->process(inst, (const void *)in_buf, (in_buf != 0U) ? in_size : 0U,
				  (void *)out_buf, (out_buf != 0U) ? out_capacity : 0U, &used);
	if (ret != 0) {
		return ret;
	}

	if (out_buf == 0U) {
		return 0;
	}

	if (used > out_capacity) {
		return -MPIPE_FUNC_EMSGSIZE;
	}

	/* The other core reads the output next */
	if (used > 0U && server->flush != NULL) {
		server->flush((void *)out_buf, used);
	}

	if (out_size != NULL) {
		*out_size = used;
	}

	return 0;
}

int mpipe_func_server_set_state(struct mpipe_func_server *server, uint32_t instance,
				uint8_t transition)
{
	struct mpipe_func_instance *inst = mpipe_func_server_get_instance(server, instance);

	if (inst == NULL) {
		return -MPIPE_FUNC_EINVAL;
	}

	switch (transition) {
	case MPIPE_FUNC_STATE_CHANGE_READY_TO_PAUSED:
	case MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_READY:
	case MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_PLAYING:
	case MPIPE_FUNC_STATE_CHANGE_PLAYING_TO_PAUSED:
		break;
	default:
		return -MPIPE_FUNC_EINVAL;
	}

	if (inst->func->set_state == NULL) {
		return 0;
	}

	return inst->func->set_state(inst, (enum mpipe_func_state_change)transition);
}

int mpipe_func_server_eos(struct mpipe_func_server *server, uint32_t instance)
{
	struct mpipe_func_instance *inst = mpipe_func_server_get_instance(server, instance);

	if (inst == NULL) {
		return -MPIPE_FUNC_EINVAL;
	}

	if (inst->func->eos == NULL) {
		return 0;
	}

	return inst->func->eos(inst);
}
