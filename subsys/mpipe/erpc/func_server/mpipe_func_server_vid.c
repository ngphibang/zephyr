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

/* The capabilities of one side of a video function */
struct vid_side {
	const struct mpipe_func_vid_cap *caps;
	uint8_t num_caps;
};

/* The video function of an instance, NULL with the error to answer */
static const struct mpipe_func_vid *vid_of(struct mpipe_func_server *server, uint32_t instance,
					   struct mpipe_func_instance **inst, int *err)
{
	*inst = mpipe_func_server_get_instance(server, instance);
	if (*inst == NULL) {
		*err = -MPIPE_FUNC_EINVAL;
		return NULL;
	}

	if ((*inst)->func->vid == NULL) {
		*err = -MPIPE_FUNC_ENOTSUP;
	}

	return (*inst)->func->vid;
}

static bool vid_side_of(const struct mpipe_func_vid *vid, uint8_t direction, struct vid_side *side)
{
	if (direction == MPIPE_FUNC_PAD_SINK) {
		side->caps = vid->in_caps;
		side->num_caps = vid->num_in_caps;
	} else if (direction == MPIPE_FUNC_PAD_SRC) {
		side->caps = vid->out_caps;
		side->num_caps = vid->num_out_caps;
	} else {
		return false;
	}

	return true;
}

static bool on_step(uint32_t value, uint32_t min, uint16_t step)
{
	return step <= 1U || ((value - min) % step) == 0U;
}

/* The capability of a side that holds a format, NULL when none does */
static const struct mpipe_func_vid_cap *vid_side_find(const struct vid_side *side,
						      const struct mpipe_func_vid_format *fmt)
{
	for (uint8_t i = 0; i < side->num_caps; i++) {
		const struct mpipe_func_vid_cap *cap = &side->caps[i];

		if (fmt->pixelformat == cap->pixelformat && fmt->width >= cap->width_min &&
		    fmt->width <= cap->width_max && fmt->height >= cap->height_min &&
		    fmt->height <= cap->height_max &&
		    on_step(fmt->width, cap->width_min, cap->width_step) &&
		    on_step(fmt->height, cap->height_min, cap->height_step)) {
			return cap;
		}
	}

	return NULL;
}

int mpipe_func_server_vid_get_buf_caps(struct mpipe_func_server *server, uint32_t instance,
				       uint8_t direction, uint8_t *min_buffers, uint16_t *buf_align)
{
	struct mpipe_func_instance *inst;
	const struct mpipe_func_vid *vid;
	int err = 0;

	vid = vid_of(server, instance, &inst, &err);
	if (vid == NULL) {
		return err;
	}

	if (direction == MPIPE_FUNC_PAD_SINK) {
		*min_buffers = vid->in_min_buffers;
		*buf_align = vid->in_align;
	} else if (direction == MPIPE_FUNC_PAD_SRC) {
		*min_buffers = vid->out_min_buffers;
		*buf_align = vid->out_align;
	} else {
		return -MPIPE_FUNC_EINVAL;
	}

	if (*min_buffers == 0U) {
		*min_buffers = 1U;
	}

	if (*buf_align == 0U) {
		*buf_align = 1U;
	}

	return 0;
}

int mpipe_func_server_vid_get_caps(struct mpipe_func_server *server, uint32_t instance,
				   uint8_t direction, uint8_t ind, struct mpipe_func_vid_cap *cap)
{
	struct mpipe_func_instance *inst;
	const struct mpipe_func_vid *vid;
	struct vid_side side;
	int err = 0;

	vid = vid_of(server, instance, &inst, &err);
	if (vid == NULL) {
		return err;
	}

	if (!vid_side_of(vid, direction, &side)) {
		return -MPIPE_FUNC_EINVAL;
	}

	if (ind >= side.num_caps) {
		return -MPIPE_FUNC_ENOENT;
	}

	*cap = side.caps[ind];

	return 0;
}

int mpipe_func_server_vid_set_format(struct mpipe_func_server *server, uint32_t instance,
				     struct mpipe_func_vid_format *fmt)
{
	struct mpipe_func_instance *inst;
	const struct mpipe_func_vid *vid;
	const struct mpipe_func_vid_cap *cap;
	struct mpipe_func_vid_format *kept;
	struct vid_side side;
	uint64_t pitch;
	uint64_t size;
	int err = 0;

	vid = vid_of(server, instance, &inst, &err);
	if (vid == NULL) {
		return err;
	}

	if (fmt->type == MPIPE_FUNC_VID_BUF_TYPE_INPUT) {
		(void)vid_side_of(vid, MPIPE_FUNC_PAD_SINK, &side);
		kept = &inst->vid_in;
	} else if (fmt->type == MPIPE_FUNC_VID_BUF_TYPE_OUTPUT) {
		(void)vid_side_of(vid, MPIPE_FUNC_PAD_SRC, &side);
		kept = &inst->vid_out;
	} else {
		return -MPIPE_FUNC_EINVAL;
	}

	cap = vid_side_find(&side, fmt);
	if (cap == NULL) {
		return -MPIPE_FUNC_ENOTSUP;
	}

	/* A line of a compressed frame has no size of its own */
	pitch = ((uint64_t)fmt->width * cap->bits_per_pixel + 7U) / 8U;
	size = pitch * fmt->height;
	if (size > UINT32_MAX) {
		return -MPIPE_FUNC_ENOTSUP;
	}

	fmt->pitch = cap->compressed ? 0U : (uint32_t)pitch;
	fmt->size = (uint32_t)size;

	if (vid->set_format != NULL) {
		err = vid->set_format(inst, fmt);
		if (err != 0) {
			return err;
		}
	}

	*kept = *fmt;

	return 0;
}

int mpipe_func_server_vid_transform_cap(struct mpipe_func_server *server, uint32_t instance,
					uint8_t direction, uint16_t ind,
					const struct mpipe_func_vid_cap *cap,
					struct mpipe_func_vid_cap *other)
{
	struct mpipe_func_instance *inst;
	const struct mpipe_func_vid *vid;
	struct vid_side from;
	struct vid_side to;
	bool known = false;
	int err = 0;

	vid = vid_of(server, instance, &inst, &err);
	if (vid == NULL) {
		return err;
	}

	if (!vid_side_of(vid, direction, &to)) {
		return -MPIPE_FUNC_EINVAL;
	}

	if (vid->transform_cap != NULL) {
		return vid->transform_cap(inst, (enum mpipe_func_pad)direction, ind, cap, other);
	}

	(void)vid_side_of(
		vid, (direction == MPIPE_FUNC_PAD_SRC) ? MPIPE_FUNC_PAD_SINK : MPIPE_FUNC_PAD_SRC,
		&from);

	for (uint8_t i = 0; i < from.num_caps; i++) {
		if (from.caps[i].pixelformat == cap->pixelformat) {
			known = true;
			break;
		}
	}

	if (!known || ind >= to.num_caps) {
		return -MPIPE_FUNC_ENOENT;
	}

	/* The function keeps the sizes: only the pixel format is the other side's */
	*other = *cap;
	other->pixelformat = to.caps[ind].pixelformat;
	other->bits_per_pixel = to.caps[ind].bits_per_pixel;
	other->compressed = to.caps[ind].compressed;

	return 0;
}
