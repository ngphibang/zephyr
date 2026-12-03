/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The function server, the server of client elements for a core that does not
 * run the Multimedia Pipeline, driven by real client elements:
 *
 *   transform:  app_src -> vid_transform_client -> app_sink
 *   two:        app_src -> vid_transform_client -> vid_transform_client -> app_sink
 *   sink:       app_src -> vid_sink_client
 *   source:     vid_src_client -> app_sink
 *
 * A test channel stands for the RPC backend: it calls the function server
 * directly, with the video types converted as a backend converts them.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/drivers/video.h>
#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>
#include <zephyr/ztest.h>
#include <zephyr/zbus/zbus.h>

#include <zephyr/mpipe/mpipe.h>
#include <zephyr/mpipe/base/mpipe_app_sink.h>
#include <zephyr/mpipe/base/mpipe_app_src.h>
#include <zephyr/mpipe/erpc/mpipe_func_server.h>
#include <zephyr/mpipe/vid/mpipe_vid_sink_client.h>
#include <zephyr/mpipe/vid/mpipe_vid_src_client.h>
#include <zephyr/mpipe/vid/mpipe_vid_transform_client.h>

ZBUS_MSG_SUBSCRIBER_DEFINE(test_func_sub);

#define TEST_WIDTH    16U
#define TEST_HEIGHT   8U
#define TEST_FRAME    (TEST_WIDTH * TEST_HEIGHT * 2U)
#define TEST_BUFS     5U
#define TEST_TIMEOUT  K_SECONDS(1)
/* How long the source function waits for a frame before it says "ask again" */
#define TEST_SRC_WAIT K_MSEC(20)

BUILD_ASSERT(TEST_FRAME <= CONFIG_MPIPE_BASE_APP_SRC_BUF_SZ);

/*
 * The numbers a client element acts on are the same on every core. The two
 * others the function server answers with are not those of the C library the
 * simulator uses, so the tests name them as the function server does.
 */
BUILD_ASSERT(MPIPE_FUNC_ENOENT == ENOENT);
BUILD_ASSERT(MPIPE_FUNC_EAGAIN == EAGAIN);
BUILD_ASSERT(MPIPE_FUNC_EBUSY == EBUSY);
BUILD_ASSERT(MPIPE_FUNC_EINVAL == EINVAL);
BUILD_ASSERT(MPIPE_FUNC_ENODATA == ENODATA);

/* And its names are those of the pipeline and of the video API */
BUILD_ASSERT((int)MPIPE_FUNC_PAD_SRC == (int)MPIPE_PAD_SRC);
BUILD_ASSERT((int)MPIPE_FUNC_PAD_SINK == (int)MPIPE_PAD_SINK);
BUILD_ASSERT((int)MPIPE_FUNC_VID_BUF_TYPE_INPUT == (int)VIDEO_BUF_TYPE_INPUT);
BUILD_ASSERT((int)MPIPE_FUNC_VID_BUF_TYPE_OUTPUT == (int)VIDEO_BUF_TYPE_OUTPUT);
BUILD_ASSERT((int)MPIPE_FUNC_STATE_CHANGE_READY_TO_PAUSED ==
	     (int)MPIPE_STATE_CHANGE_READY_TO_PAUSED);
BUILD_ASSERT((int)MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_READY ==
	     (int)MPIPE_STATE_CHANGE_PAUSED_TO_READY);
BUILD_ASSERT((int)MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_PLAYING ==
	     (int)MPIPE_STATE_CHANGE_PAUSED_TO_PLAYING);
BUILD_ASSERT((int)MPIPE_FUNC_STATE_CHANGE_PLAYING_TO_PAUSED ==
	     (int)MPIPE_STATE_CHANGE_PLAYING_TO_PAUSED);

enum {
	PIPE_ID,
	SRC_ID,
	CLIENT_ID,
	SECOND_CLIENT_ID,
	SINK_ID,
};

/* The functions of the server, by their number */
enum {
	FUNC_INVERT,
	FUNC_SINK,
	FUNC_SOURCE,
	FUNC_HOOKS,
	FUNC_PLAIN,
	FUNC_NONE,
	FUNC_COUNT,
};

#define TEST_INSTANCES 4U

/* What the inverting function keeps for each client element */
struct invert_state {
	uint32_t frames;
	uint32_t eos;
	uint8_t transitions[8];
	uint8_t num_transitions;
};

static struct {
	struct invert_state invert[2];
	uint8_t invert_used;
	/* The buffers of the last call of the inverting function */
	const void *last_in;
	void *last_out;
	/* The next call writes this many bytes more than it was given room for */
	uint32_t overrun;
	/* The next open of the function with hooks fails */
	bool open_fails;

	/* What the cache hooks were last called with */
	void *invalidated;
	uint32_t invalidated_size;
	void *flushed;
	uint32_t flushed_size;

	/* The sink function: its last frame, and one count per frame */
	uint8_t sink_frame[TEST_FRAME];
	struct k_sem sink_sem;

	/* The source function: one count per frame it may give, then the end */
	struct k_sem src_sem;
	bool src_ended;
	uint8_t src_seed;
} fx;

static int invert_open(struct mpipe_func_instance *inst)
{
	if (fx.invert_used >= ARRAY_SIZE(fx.invert)) {
		return -MPIPE_FUNC_EBUSY;
	}

	inst->user = &fx.invert[fx.invert_used];
	fx.invert_used++;

	return 0;
}

static int invert_process(struct mpipe_func_instance *inst, const void *in, uint32_t in_size,
			  void *out, uint32_t out_capacity, uint32_t *out_size)
{
	struct invert_state *state = inst->user;
	const uint8_t *src = in;
	uint8_t *dst = out;

	fx.last_in = in;
	fx.last_out = out;

	if (in == NULL || out == NULL || in_size > out_capacity) {
		return -MPIPE_FUNC_EINVAL;
	}

	for (uint32_t i = 0; i < in_size; i++) {
		dst[i] = (uint8_t)~src[i];
	}

	state->frames++;
	*out_size = in_size + fx.overrun;
	fx.overrun = 0;

	return 0;
}

static int invert_set_state(struct mpipe_func_instance *inst,
			    enum mpipe_func_state_change transition)
{
	struct invert_state *state = inst->user;

	if (state->num_transitions < ARRAY_SIZE(state->transitions)) {
		state->transitions[state->num_transitions] = (uint8_t)transition;
		state->num_transitions++;
	}

	return 0;
}

static int invert_eos(struct mpipe_func_instance *inst)
{
	struct invert_state *state = inst->user;

	state->eos++;

	return 0;
}

static int sink_process(struct mpipe_func_instance *inst, const void *in, uint32_t in_size,
			void *out, uint32_t out_capacity, uint32_t *out_size)
{
	ARG_UNUSED(inst);
	ARG_UNUSED(out_capacity);
	ARG_UNUSED(out_size);

	if (in == NULL || out != NULL || in_size != TEST_FRAME) {
		return -MPIPE_FUNC_EINVAL;
	}

	memcpy(fx.sink_frame, in, in_size);
	k_sem_give(&fx.sink_sem);

	return 0;
}

static int source_process(struct mpipe_func_instance *inst, const void *in, uint32_t in_size,
			  void *out, uint32_t out_capacity, uint32_t *out_size)
{
	uint8_t *dst = out;

	ARG_UNUSED(inst);
	ARG_UNUSED(in_size);

	if (in != NULL || out == NULL || out_capacity < TEST_FRAME) {
		return -MPIPE_FUNC_EINVAL;
	}

	if (fx.src_ended) {
		return -MPIPE_FUNC_ENODATA;
	}

	/* A source waits a little for its next frame: the element asks again at once */
	if (k_sem_take(&fx.src_sem, TEST_SRC_WAIT) != 0) {
		return -MPIPE_FUNC_EAGAIN;
	}

	for (uint32_t i = 0; i < TEST_FRAME; i++) {
		dst[i] = (uint8_t)(fx.src_seed + i);
	}

	fx.src_seed++;
	*out_size = TEST_FRAME;

	return 0;
}

static int hooks_open(struct mpipe_func_instance *inst)
{
	ARG_UNUSED(inst);

	return fx.open_fails ? -MPIPE_FUNC_EINVAL : 0;
}

/* A function that has its say on a format: one line more than the frame needs */
static int hooks_set_format(struct mpipe_func_instance *inst, struct mpipe_func_vid_format *fmt)
{
	ARG_UNUSED(inst);

	if (fmt->width == 48U) {
		return -MPIPE_FUNC_ENOTSUP;
	}

	fmt->size += fmt->pitch;

	return 0;
}

/* A function that halves the frame, as a scaler would */
static int hooks_transform_cap(struct mpipe_func_instance *inst, enum mpipe_func_pad to,
			       uint16_t ind, const struct mpipe_func_vid_cap *cap,
			       struct mpipe_func_vid_cap *other)
{
	ARG_UNUSED(inst);

	if (to != MPIPE_FUNC_PAD_SRC || ind > 0U) {
		return -MPIPE_FUNC_ENOENT;
	}

	*other = *cap;
	other->width_min = cap->width_min / 2U;
	other->width_max = cap->width_max / 2U;

	return 0;
}

static int plain_process(struct mpipe_func_instance *inst, const void *in, uint32_t in_size,
			 void *out, uint32_t out_capacity, uint32_t *out_size)
{
	ARG_UNUSED(inst);
	ARG_UNUSED(in);
	ARG_UNUSED(in_size);
	ARG_UNUSED(out);
	ARG_UNUSED(out_capacity);
	ARG_UNUSED(out_size);

	return 0;
}

#define TEST_CAP(pixfmt, bpp)                                                                      \
	{                                                                                          \
		.pixelformat = (pixfmt),                                                           \
		.width_min = 8U,                                                                   \
		.width_max = 64U,                                                                  \
		.height_min = 8U,                                                                  \
		.height_max = 64U,                                                                 \
		.width_step = 8U,                                                                  \
		.height_step = 8U,                                                                 \
		.bits_per_pixel = (bpp),                                                           \
	}

static const struct mpipe_func_vid_cap rgb565_caps[] = {
	TEST_CAP(VIDEO_PIX_FMT_RGB565, 16U),
};

/* A source has one frame size: the element has nothing upstream to take one from */
static const struct mpipe_func_vid_cap frame_caps[] = {
	{
		.pixelformat = VIDEO_PIX_FMT_RGB565,
		.width_min = TEST_WIDTH,
		.width_max = TEST_WIDTH,
		.height_min = TEST_HEIGHT,
		.height_max = TEST_HEIGHT,
		.bits_per_pixel = 16U,
	},
};

static const struct mpipe_func_vid_cap two_caps[] = {
	TEST_CAP(VIDEO_PIX_FMT_RGB565, 16U),
	TEST_CAP(VIDEO_PIX_FMT_XRGB32, 32U),
};

static const struct mpipe_func_vid_cap jpeg_caps[] = {
	{
		.pixelformat = VIDEO_PIX_FMT_JPEG,
		.width_min = 8U,
		.width_max = 64U,
		.height_min = 8U,
		.height_max = 64U,
		.bits_per_pixel = 8U,
		.compressed = true,
	},
};

static const struct mpipe_func_vid invert_vid = {
	.in_caps = rgb565_caps,
	.num_in_caps = ARRAY_SIZE(rgb565_caps),
	.out_caps = rgb565_caps,
	.num_out_caps = ARRAY_SIZE(rgb565_caps),
};

static const struct mpipe_func_vid sink_vid = {
	.in_caps = rgb565_caps,
	.num_in_caps = ARRAY_SIZE(rgb565_caps),
};

static const struct mpipe_func_vid source_vid = {
	.out_caps = frame_caps,
	.num_out_caps = ARRAY_SIZE(frame_caps),
};

static const struct mpipe_func_vid hooks_vid = {
	.in_caps = jpeg_caps,
	.num_in_caps = ARRAY_SIZE(jpeg_caps),
	.out_caps = two_caps,
	.num_out_caps = ARRAY_SIZE(two_caps),
	.in_min_buffers = 3U,
	.out_align = 64U,
	.set_format = hooks_set_format,
	.transform_cap = hooks_transform_cap,
};

/* The same tables without the hooks: the function server answers by itself */
static const struct mpipe_func_vid tables_vid = {
	.in_caps = jpeg_caps,
	.num_in_caps = ARRAY_SIZE(jpeg_caps),
	.out_caps = two_caps,
	.num_out_caps = ARRAY_SIZE(two_caps),
};

static const struct mpipe_func functions[FUNC_COUNT] = {
	[FUNC_INVERT] = {
		.process = invert_process,
		.open = invert_open,
		.set_state = invert_set_state,
		.eos = invert_eos,
		.vid = &invert_vid,
		.max_instances = 2U,
	},
	[FUNC_SINK] = {
		.process = sink_process,
		.vid = &sink_vid,
	},
	[FUNC_SOURCE] = {
		.process = source_process,
		.vid = &source_vid,
	},
	[FUNC_HOOKS] = {
		.process = plain_process,
		.open = hooks_open,
		.vid = &hooks_vid,
	},
	[FUNC_PLAIN] = {
		.process = plain_process,
	},
	/* FUNC_NONE has no callback: the server has no such function */
};

static struct mpipe_func_instance instances[TEST_INSTANCES];
static struct mpipe_func_server server;
/* A backend gives the server one call at a time */
static K_MUTEX_DEFINE(server_lock);

static void test_invalidate(void *addr, uint32_t size)
{
	fx.invalidated = addr;
	fx.invalidated_size = size;
}

static void test_flush(void *addr, uint32_t size)
{
	fx.flushed = addr;
	fx.flushed_size = size;
}

/* A channel to one function of the server */
struct func_channel {
	struct mpipe_rpc_channel channel;
	uint32_t function;
	uint32_t instance;
};

static struct func_channel *func_channel_of(struct mpipe_rpc_channel *channel)
{
	return CONTAINER_OF(channel, struct func_channel, channel);
}

static int func_channel_open(struct mpipe_rpc_channel *channel)
{
	struct func_channel *fc = func_channel_of(channel);
	int ret;

	(void)k_mutex_lock(&server_lock, K_FOREVER);
	ret = mpipe_func_server_open(&server, fc->function, &fc->instance);
	(void)k_mutex_unlock(&server_lock);

	return ret;
}

static int func_channel_process(struct mpipe_rpc_channel *channel, uintptr_t in_buf, uint32_t in_sz,
				uintptr_t out_buf, uint32_t out_cap, uint32_t *out_sz)
{
	struct func_channel *fc = func_channel_of(channel);
	int ret;

	(void)k_mutex_lock(&server_lock, K_FOREVER);
	ret = mpipe_func_server_process(&server, fc->instance, in_buf, in_sz, out_buf, out_cap,
					out_sz);
	(void)k_mutex_unlock(&server_lock);

	return ret;
}

static int func_channel_set_state(struct mpipe_rpc_channel *channel,
				  enum mpipe_state_change transition)
{
	struct func_channel *fc = func_channel_of(channel);
	int ret;

	(void)k_mutex_lock(&server_lock, K_FOREVER);
	ret = mpipe_func_server_set_state(&server, fc->instance, (uint8_t)transition);
	(void)k_mutex_unlock(&server_lock);

	return ret;
}

static int func_channel_eos(struct mpipe_rpc_channel *channel)
{
	struct func_channel *fc = func_channel_of(channel);
	int ret;

	(void)k_mutex_lock(&server_lock, K_FOREVER);
	ret = mpipe_func_server_eos(&server, fc->instance);
	(void)k_mutex_unlock(&server_lock);

	return ret;
}

static const struct mpipe_rpc_channel_api func_channel_api = {
	.open = func_channel_open,
	.process = func_channel_process,
	.set_state = func_channel_set_state,
	.eos = func_channel_eos,
};

static void cap_to_vfc(const struct mpipe_func_vid_cap *cap, struct video_format_cap *vfc)
{
	vfc->pixelformat = cap->pixelformat;
	vfc->width_min = cap->width_min;
	vfc->width_max = cap->width_max;
	vfc->height_min = cap->height_min;
	vfc->height_max = cap->height_max;
	vfc->width_step = cap->width_step;
	vfc->height_step = cap->height_step;
}

static int func_get_buf_caps(struct mpipe_rpc_channel *channel, enum mpipe_pad_direction direction,
			     uint8_t *min_buffers, uint16_t *buf_align)
{
	return mpipe_func_server_vid_get_buf_caps(&server, func_channel_of(channel)->instance,
						  (uint8_t)direction, min_buffers, buf_align);
}

static int func_get_format_caps(struct mpipe_rpc_channel *channel,
				enum mpipe_pad_direction direction, uint8_t ind,
				struct video_format_cap *vfc)
{
	struct mpipe_func_vid_cap cap;
	int ret;

	ret = mpipe_func_server_vid_get_caps(&server, func_channel_of(channel)->instance,
					     (uint8_t)direction, ind, &cap);
	if (ret != 0) {
		return ret;
	}

	cap_to_vfc(&cap, vfc);

	return 0;
}

static int func_set_format(struct mpipe_rpc_channel *channel, struct video_format *fmt)
{
	struct mpipe_func_vid_format vid = {
		.type = (uint8_t)fmt->type,
		.pixelformat = fmt->pixelformat,
		.width = fmt->width,
		.height = fmt->height,
	};
	int ret;

	ret = mpipe_func_server_vid_set_format(&server, func_channel_of(channel)->instance, &vid);
	if (ret != 0) {
		return ret;
	}

	fmt->pitch = vid.pitch;
	fmt->size = vid.size;

	return 0;
}

static int func_transform_cap(struct mpipe_rpc_channel *channel, enum mpipe_pad_direction direction,
			      uint16_t ind, const struct video_format_cap *vfc,
			      struct video_format_cap *other_vfc)
{
	struct mpipe_func_vid_cap cap = {
		.pixelformat = vfc->pixelformat,
		.width_min = vfc->width_min,
		.width_max = vfc->width_max,
		.height_min = vfc->height_min,
		.height_max = vfc->height_max,
		.width_step = vfc->width_step,
		.height_step = vfc->height_step,
	};
	struct mpipe_func_vid_cap other;
	int ret;

	ret = mpipe_func_server_vid_transform_cap(&server, func_channel_of(channel)->instance,
						  (uint8_t)direction, ind, &cap, &other);
	if (ret != 0) {
		return ret;
	}

	cap_to_vfc(&other, other_vfc);

	return 0;
}

static const struct mpipe_vid_rpc_format_api func_format_api = {
	.get_buf_caps = func_get_buf_caps,
	.get_format_caps = func_get_format_caps,
	.set_format = func_set_format,
	.transform_cap = func_transform_cap,
};

static struct {
	struct mpipe pipeline;
	struct mpipe_app_src app_src;
	struct mpipe_vid_transform_client client;
	struct func_channel channel;
	struct mpipe_app_sink app_sink;
} xf;

static struct {
	struct mpipe pipeline;
	struct mpipe_app_src app_src;
	struct mpipe_vid_transform_client client[2];
	struct func_channel channel[2];
	struct mpipe_app_sink app_sink;
} two;

static struct {
	struct mpipe pipeline;
	struct mpipe_app_src app_src;
	struct mpipe_vid_sink_client client;
	struct func_channel channel;
} sk;

static struct {
	struct mpipe pipeline;
	struct mpipe_vid_src_client client;
	struct func_channel channel;
	struct mpipe_app_sink app_sink;
} sc;

static void func_channel_bind(struct func_channel *fc, uint32_t function)
{
	fc->function = function;
	mpipe_rpc_channel_init(&fc->channel, &func_channel_api);
}

static void set_src_caps(struct mpipe_app_src *app_src)
{
	struct mpipe_structure caps;

	zassert_ok(mpipe_structure_init_fields(
		&caps, MPIPE_MEDIA_VIDEO, MPIPE_CAPS_PIXEL_FORMAT, MPIPE_TYPE_UINT,
		VIDEO_PIX_FMT_RGB565, MPIPE_CAPS_IMAGE_WIDTH, MPIPE_TYPE_UINT, TEST_WIDTH,
		MPIPE_CAPS_IMAGE_HEIGHT, MPIPE_TYPE_UINT, TEST_HEIGHT, MPIPE_CAPS_END));
	zassert_ok(mpipe_object_set_properties((struct mpipe_object *)app_src,
					       MPIPE_PROP_BASE_APP_SRC_CAPS, &caps,
					       MPIPE_PROP_LIST_END));
}

static void func_before(void *f)
{
	ARG_UNUSED(f);

	memset(&fx, 0, sizeof(fx));
	k_sem_init(&fx.sink_sem, 0, K_SEM_MAX_LIMIT);
	k_sem_init(&fx.src_sem, 0, K_SEM_MAX_LIMIT);

	mpipe_func_server_init(&server, functions, ARRAY_SIZE(functions), instances,
			       ARRAY_SIZE(instances));
	server.invalidate = test_invalidate;
	server.flush = test_flush;

	memset(&xf, 0, sizeof(xf));
	func_channel_bind(&xf.channel, FUNC_INVERT);
	zassert_ok(mpipe_pipeline_init(&xf.pipeline, PIPE_ID));
	zassert_ok(mpipe_app_src_init(&xf.app_src, SRC_ID));
	zassert_ok(mpipe_vid_transform_client_init(
		&xf.client, CLIENT_ID,
		&(struct mpipe_vid_rpc_channel){&xf.channel.channel, &func_format_api}));
	zassert_ok(mpipe_app_sink_init(&xf.app_sink, SINK_ID));
	set_src_caps(&xf.app_src);
	zassert_ok(mpipe_bin_add(
		(struct mpipe_bin *)&xf.pipeline, (struct mpipe_element *)&xf.app_src,
		(struct mpipe_element *)&xf.client, (struct mpipe_element *)&xf.app_sink, NULL));
	zassert_ok(mpipe_element_link((struct mpipe_element *)&xf.app_src,
				      (struct mpipe_element *)&xf.client,
				      (struct mpipe_element *)&xf.app_sink, NULL));

	memset(&two, 0, sizeof(two));
	zassert_ok(mpipe_pipeline_init(&two.pipeline, PIPE_ID));
	zassert_ok(mpipe_app_src_init(&two.app_src, SRC_ID));
	for (uint8_t i = 0; i < ARRAY_SIZE(two.client); i++) {
		func_channel_bind(&two.channel[i], FUNC_INVERT);
		zassert_ok(mpipe_vid_transform_client_init(
			&two.client[i], CLIENT_ID + i,
			&(struct mpipe_vid_rpc_channel){&two.channel[i].channel,
							&func_format_api}));
	}
	zassert_ok(mpipe_app_sink_init(&two.app_sink, SINK_ID));
	set_src_caps(&two.app_src);
	zassert_ok(mpipe_bin_add(
		(struct mpipe_bin *)&two.pipeline, (struct mpipe_element *)&two.app_src,
		(struct mpipe_element *)&two.client[0], (struct mpipe_element *)&two.client[1],
		(struct mpipe_element *)&two.app_sink, NULL));
	zassert_ok(mpipe_element_link((struct mpipe_element *)&two.app_src,
				      (struct mpipe_element *)&two.client[0],
				      (struct mpipe_element *)&two.client[1],
				      (struct mpipe_element *)&two.app_sink, NULL));

	memset(&sk, 0, sizeof(sk));
	func_channel_bind(&sk.channel, FUNC_SINK);
	zassert_ok(mpipe_pipeline_init(&sk.pipeline, PIPE_ID));
	zassert_ok(mpipe_app_src_init(&sk.app_src, SRC_ID));
	zassert_ok(mpipe_vid_sink_client_init(
		&sk.client, CLIENT_ID,
		&(struct mpipe_vid_rpc_channel){&sk.channel.channel, &func_format_api}));
	set_src_caps(&sk.app_src);
	zassert_ok(mpipe_bin_add((struct mpipe_bin *)&sk.pipeline,
				 (struct mpipe_element *)&sk.app_src,
				 (struct mpipe_element *)&sk.client, NULL));
	zassert_ok(mpipe_element_link((struct mpipe_element *)&sk.app_src,
				      (struct mpipe_element *)&sk.client, NULL));

	memset(&sc, 0, sizeof(sc));
	func_channel_bind(&sc.channel, FUNC_SOURCE);
	zassert_ok(mpipe_pipeline_init(&sc.pipeline, PIPE_ID));
	zassert_ok(mpipe_vid_src_client_init(
		&sc.client, CLIENT_ID,
		&(struct mpipe_vid_rpc_channel){&sc.channel.channel, &func_format_api}));
	zassert_ok(mpipe_app_sink_init(&sc.app_sink, SINK_ID));
	zassert_ok(mpipe_bin_add((struct mpipe_bin *)&sc.pipeline,
				 (struct mpipe_element *)&sc.client,
				 (struct mpipe_element *)&sc.app_sink, NULL));
	zassert_ok(mpipe_element_link((struct mpipe_element *)&sc.client,
				      (struct mpipe_element *)&sc.app_sink, NULL));
}

static void func_after(void *f)
{
	ARG_UNUSED(f);

	/* Also runs when the test failed before tearing its pipelines down */
	fx.src_ended = true;
	(void)mpipe_element_set_state((struct mpipe_element *)&xf.pipeline, MPIPE_STATE_READY);
	(void)mpipe_element_set_state((struct mpipe_element *)&two.pipeline, MPIPE_STATE_READY);
	(void)mpipe_element_set_state((struct mpipe_element *)&sk.pipeline, MPIPE_STATE_READY);
	(void)mpipe_element_set_state((struct mpipe_element *)&sc.pipeline, MPIPE_STATE_READY);
}

ZTEST_SUITE(test_func_server, NULL, NULL, func_before, func_after, NULL);

static void push_frame(struct mpipe_app_src *app_src, uint8_t seed)
{
	uint8_t frame[TEST_FRAME];

	for (uint32_t i = 0; i < TEST_FRAME; i++) {
		frame[i] = (uint8_t)(seed + i);
	}

	zassert_ok(mpipe_app_src_push(app_src, frame, TEST_FRAME, TEST_TIMEOUT));
}

static void wait_eos(struct mpipe *pipeline)
{
	struct zbus_channel *bus = mpipe_element_get_bus_chan((struct mpipe_element *)pipeline);
	const struct zbus_channel *chan;
	struct mpipe_message msg;

	zassert_ok(zbus_chan_add_obs(bus, &test_func_sub, K_FOREVER));
	zassert_ok(zbus_sub_wait_msg(&test_func_sub, &chan, &msg, TEST_TIMEOUT), "no EOS");
	zassert_equal(msg.type, MPIPE_MESSAGE_EOS);
	zassert_ok(zbus_chan_rm_obs(bus, &test_func_sub, K_FOREVER));
}

/* One frame through the inverting function, checked byte by byte */
static void invert_one(uint8_t seed)
{
	struct net_buf *buf;

	push_frame(&xf.app_src, seed);
	zassert_ok(mpipe_app_sink_pull(&xf.app_sink, &buf, TEST_TIMEOUT), "no output");
	zassert_equal(mpipe_buffer_get_meta(buf)->bytes_used, TEST_FRAME);
	for (uint32_t i = 0; i < TEST_FRAME; i++) {
		zassert_equal(buf->data[i], (uint8_t)~(uint8_t)(seed + i), "byte %u", i);
	}
	net_buf_unref(buf);
}

ZTEST(test_func_server, test_transform)
{
	struct mpipe_element *pipeline = (struct mpipe_element *)&xf.pipeline;
	const struct invert_state *state = &fx.invert[0];
	const struct mpipe_func_instance *inst;

	zassert_ok(mpipe_element_set_state(pipeline, MPIPE_STATE_PLAYING));

	/* The element opened the function and applied the format of each side */
	inst = mpipe_func_server_get_instance(&server, xf.channel.instance);
	zassert_not_null(inst);
	zassert_equal(inst->func, &functions[FUNC_INVERT]);
	zassert_equal(inst->vid_in.width, TEST_WIDTH);
	zassert_equal(inst->vid_in.height, TEST_HEIGHT);
	zassert_equal(inst->vid_in.pitch, TEST_WIDTH * 2U);
	zassert_equal(inst->vid_in.size, TEST_FRAME);
	zassert_equal(inst->vid_out.pixelformat, VIDEO_PIX_FMT_RGB565);
	zassert_equal(inst->vid_out.size, TEST_FRAME);

	for (uint8_t i = 0; i < TEST_BUFS; i++) {
		invert_one((uint8_t)(i * 10U));
	}
	zassert_equal(state->frames, TEST_BUFS);

	/* The input was dropped from the cache before the call, the output written out after */
	zassert_equal(fx.invalidated, fx.last_in);
	zassert_equal(fx.invalidated_size, TEST_FRAME);
	zassert_equal(fx.flushed, fx.last_out);
	zassert_equal(fx.flushed_size, TEST_FRAME);

	/* A stop and a start again use the instance the element has */
	zassert_ok(mpipe_element_set_state(pipeline, MPIPE_STATE_READY));
	zassert_ok(mpipe_element_set_state(pipeline, MPIPE_STATE_PLAYING));
	zassert_equal(fx.invert_used, 1, "the function was opened again");
	invert_one(7);

	zassert_ok(mpipe_app_src_eos(&xf.app_src, TEST_TIMEOUT));
	wait_eos(&xf.pipeline);
	zassert_equal(state->eos, 1);

	zassert_ok(mpipe_element_set_state(pipeline, MPIPE_STATE_READY));

	/* Every transition but READY to PAUSED reached the function, in order */
	zassert_equal(state->num_transitions, 6);
	zassert_equal(state->transitions[0], MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_PLAYING);
	zassert_equal(state->transitions[1], MPIPE_FUNC_STATE_CHANGE_PLAYING_TO_PAUSED);
	zassert_equal(state->transitions[2], MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_READY);
	zassert_equal(state->transitions[3], MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_PLAYING);
	zassert_equal(state->transitions[4], MPIPE_FUNC_STATE_CHANGE_PLAYING_TO_PAUSED);
	zassert_equal(state->transitions[5], MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_READY);
}

/* Two elements on one function: an instance and a state each */
ZTEST(test_func_server, test_two_elements_on_one_function)
{
	struct mpipe_element *pipeline = (struct mpipe_element *)&two.pipeline;
	struct net_buf *buf;
	uint32_t instance;

	zassert_ok(mpipe_element_set_state(pipeline, MPIPE_STATE_PLAYING));
	zassert_not_equal(two.channel[0].instance, two.channel[1].instance);

	for (uint8_t n = 0; n < TEST_BUFS; n++) {
		push_frame(&two.app_src, n);
		zassert_ok(mpipe_app_sink_pull(&two.app_sink, &buf, TEST_TIMEOUT), "no output");
		/* Inverted twice */
		for (uint32_t i = 0; i < TEST_FRAME; i++) {
			zassert_equal(buf->data[i], (uint8_t)(n + i), "byte %u", i);
		}
		net_buf_unref(buf);
	}

	zassert_equal(fx.invert[0].frames, TEST_BUFS);
	zassert_equal(fx.invert[1].frames, TEST_BUFS);

	/* The function takes two elements: a third is refused, and so is an unknown function */
	zassert_equal(mpipe_func_server_open(&server, FUNC_INVERT, &instance), -EBUSY);
	zassert_equal(mpipe_func_server_open(&server, FUNC_NONE, &instance), -ENOENT);
	zassert_equal(mpipe_func_server_open(&server, FUNC_COUNT, &instance), -ENOENT);

	zassert_ok(mpipe_element_set_state(pipeline, MPIPE_STATE_READY));
}

ZTEST(test_func_server, test_sink)
{
	struct mpipe_element *pipeline = (struct mpipe_element *)&sk.pipeline;

	zassert_ok(mpipe_element_set_state(pipeline, MPIPE_STATE_PLAYING));

	for (uint8_t n = 0; n < TEST_BUFS; n++) {
		push_frame(&sk.app_src, (uint8_t)(n * 3U));
		zassert_ok(k_sem_take(&fx.sink_sem, TEST_TIMEOUT), "frame %u not received", n);
		for (uint32_t i = 0; i < TEST_FRAME; i++) {
			zassert_equal(fx.sink_frame[i], (uint8_t)(n * 3U + i), "byte %u", i);
		}
	}

	/* A sink gives no output: nothing is written out of the cache */
	zassert_is_null(fx.flushed);

	zassert_ok(mpipe_element_set_state(pipeline, MPIPE_STATE_READY));
}

ZTEST(test_func_server, test_source)
{
	struct mpipe_element *pipeline = (struct mpipe_element *)&sc.pipeline;
	struct net_buf *buf;

	zassert_ok(mpipe_element_set_state(pipeline, MPIPE_STATE_PLAYING));

	/* Nothing yet: the function says "ask again" and the element does */
	zassert_equal(mpipe_app_sink_pull(&sc.app_sink, &buf, K_MSEC(100)), -EAGAIN);

	for (uint8_t n = 0; n < TEST_BUFS; n++) {
		k_sem_give(&fx.src_sem);
		zassert_ok(mpipe_app_sink_pull(&sc.app_sink, &buf, TEST_TIMEOUT), "no frame");
		zassert_equal(mpipe_buffer_get_meta(buf)->bytes_used, TEST_FRAME);
		for (uint32_t i = 0; i < TEST_FRAME; i++) {
			zassert_equal(buf->data[i], (uint8_t)(n + i), "byte %u", i);
		}
		net_buf_unref(buf);
	}

	/* A source gets no input: nothing is dropped from the cache */
	zassert_is_null(fx.invalidated);

	/* The end of the function's stream ends the stream of the element */
	fx.src_ended = true;
	wait_eos(&sc.pipeline);

	zassert_ok(mpipe_element_set_state(pipeline, MPIPE_STATE_READY));
}

ZTEST(test_func_server, test_open)
{
	uint32_t instance[TEST_INSTANCES];
	uint32_t extra;

	/* An open that the function refuses leaves its instance free */
	fx.open_fails = true;
	zassert_equal(mpipe_func_server_open(&server, FUNC_HOOKS, &extra), -EINVAL);
	fx.open_fails = false;

	/* A function without a limit of its own takes every instance of the server */
	for (uint32_t i = 0; i < TEST_INSTANCES; i++) {
		zassert_ok(mpipe_func_server_open(&server, FUNC_PLAIN, &instance[i]));
		zassert_not_null(mpipe_func_server_get_instance(&server, instance[i]));
		for (uint32_t j = 0; j < i; j++) {
			zassert_not_equal(instance[i], instance[j]);
		}
	}
	zassert_equal(mpipe_func_server_open(&server, FUNC_PLAIN, &extra), -EBUSY);
	zassert_equal(mpipe_func_server_open(&server, FUNC_SINK, &extra), -EBUSY);

	zassert_is_null(mpipe_func_server_get_instance(&server, TEST_INSTANCES));
}

ZTEST(test_func_server, test_calls_checked)
{
	uint8_t in[TEST_FRAME] = {0};
	uint8_t out[TEST_FRAME];
	struct mpipe_func_vid_format fmt = {
		.type = MPIPE_FUNC_VID_BUF_TYPE_OUTPUT,
		.pixelformat = VIDEO_PIX_FMT_RGB565,
		.width = TEST_WIDTH,
		.height = TEST_HEIGHT,
	};
	uint32_t instance;
	uint32_t used = 99;

	/* No element opened anything yet */
	zassert_equal(mpipe_func_server_process(&server, 0, (uintptr_t)in, sizeof(in),
						(uintptr_t)out, sizeof(out), &used),
		      -EINVAL);
	zassert_equal(used, 0);
	zassert_equal(
		mpipe_func_server_set_state(&server, 0, MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_PLAYING),
		-EINVAL);
	zassert_equal(mpipe_func_server_eos(&server, 0), -EINVAL);

	zassert_ok(mpipe_func_server_open(&server, FUNC_INVERT, &instance));

	/* A call with no buffer at all, and a transition that does not exist */
	zassert_equal(mpipe_func_server_process(&server, instance, 0U, 0U, 0U, 0U, &used), -EINVAL);
	zassert_equal(mpipe_func_server_set_state(&server, instance, 2U), -EINVAL);

	/* The function wrote more than the buffer holds */
	fx.overrun = 1;
	zassert_equal(mpipe_func_server_process(&server, instance, (uintptr_t)in, sizeof(in),
						(uintptr_t)out, sizeof(out), &used),
		      -MPIPE_FUNC_EMSGSIZE);
	zassert_equal(used, 0);

	/* An output buffer smaller than the format the element applied */
	zassert_ok(mpipe_func_server_vid_set_format(&server, instance, &fmt));
	zassert_equal(mpipe_func_server_process(&server, instance, (uintptr_t)in, sizeof(in),
						(uintptr_t)out, sizeof(out) - 1U, &used),
		      -EINVAL);

	zassert_ok(mpipe_func_server_process(&server, instance, (uintptr_t)in, sizeof(in),
					     (uintptr_t)out, sizeof(out), &used));
	zassert_equal(used, sizeof(in));

	/* A function without these callbacks follows the states and the end all the same */
	zassert_ok(mpipe_func_server_open(&server, FUNC_PLAIN, &instance));
	zassert_ok(mpipe_func_server_set_state(&server, instance,
					       MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_PLAYING));
	zassert_ok(mpipe_func_server_eos(&server, instance));
}

/* The format calls answered from the tables alone */
ZTEST(test_func_server, test_formats_from_the_tables)
{
	static const struct mpipe_func server_functions[] = {
		{.process = plain_process, .vid = &tables_vid},
	};
	struct mpipe_func_instance slots[1];
	struct mpipe_func_server tables;
	struct mpipe_func_vid_cap cap;
	struct mpipe_func_vid_cap other;
	struct mpipe_func_vid_format fmt;
	uint32_t instance;
	uint16_t align;
	uint8_t min;

	mpipe_func_server_init(&tables, server_functions, ARRAY_SIZE(server_functions), slots,
			       ARRAY_SIZE(slots));
	zassert_ok(mpipe_func_server_open(&tables, 0, &instance));

	/* One buffer and no alignment unless the function says more */
	zassert_ok(mpipe_func_server_vid_get_buf_caps(&tables, instance, MPIPE_FUNC_PAD_SINK, &min,
						      &align));
	zassert_equal(min, 1);
	zassert_equal(align, 1);
	zassert_equal(mpipe_func_server_vid_get_buf_caps(&tables, instance, 0, &min, &align),
		      -EINVAL);

	/* Each side is enumerated to its end */
	zassert_ok(mpipe_func_server_vid_get_caps(&tables, instance, MPIPE_FUNC_PAD_SINK, 0, &cap));
	zassert_equal(cap.pixelformat, VIDEO_PIX_FMT_JPEG);
	zassert_equal(
		mpipe_func_server_vid_get_caps(&tables, instance, MPIPE_FUNC_PAD_SINK, 1, &cap),
		-ENOENT);
	zassert_ok(mpipe_func_server_vid_get_caps(&tables, instance, MPIPE_FUNC_PAD_SRC, 1, &cap));
	zassert_equal(cap.pixelformat, VIDEO_PIX_FMT_XRGB32);
	zassert_equal(
		mpipe_func_server_vid_get_caps(&tables, instance, MPIPE_FUNC_PAD_SRC, 2, &cap),
		-ENOENT);
	zassert_equal(mpipe_func_server_vid_get_caps(&tables, instance, 0, 0, &cap), -EINVAL);

	/* The function keeps the sizes and gives each pixel format of the other side */
	zassert_ok(mpipe_func_server_vid_get_caps(&tables, instance, MPIPE_FUNC_PAD_SINK, 0, &cap));
	zassert_ok(mpipe_func_server_vid_transform_cap(&tables, instance, MPIPE_FUNC_PAD_SRC, 0,
						       &cap, &other));
	zassert_equal(other.pixelformat, VIDEO_PIX_FMT_RGB565);
	zassert_equal(other.width_max, cap.width_max);
	zassert_ok(mpipe_func_server_vid_transform_cap(&tables, instance, MPIPE_FUNC_PAD_SRC, 1,
						       &cap, &other));
	zassert_equal(other.pixelformat, VIDEO_PIX_FMT_XRGB32);
	zassert_equal(mpipe_func_server_vid_transform_cap(&tables, instance, MPIPE_FUNC_PAD_SRC, 2,
							  &cap, &other),
		      -ENOENT);
	/* Back from the output to the input */
	zassert_ok(mpipe_func_server_vid_transform_cap(&tables, instance, MPIPE_FUNC_PAD_SINK, 0,
						       &other, &cap));
	zassert_equal(cap.pixelformat, VIDEO_PIX_FMT_JPEG);
	/* A pixel format the opposite side does not have crosses to nothing */
	zassert_equal(mpipe_func_server_vid_transform_cap(&tables, instance, MPIPE_FUNC_PAD_SRC, 0,
							  &other, &cap),
		      -ENOENT);

	/* A compressed format has a size and no pitch */
	fmt = (struct mpipe_func_vid_format){
		.type = MPIPE_FUNC_VID_BUF_TYPE_INPUT,
		.pixelformat = VIDEO_PIX_FMT_JPEG,
		.width = 40U,
		.height = 24U,
	};
	zassert_ok(mpipe_func_server_vid_set_format(&tables, instance, &fmt));
	zassert_equal(fmt.pitch, 0);
	zassert_equal(fmt.size, 40U * 24U);
	zassert_equal(slots[0].vid_in.size, 40U * 24U);

	fmt = (struct mpipe_func_vid_format){
		.type = MPIPE_FUNC_VID_BUF_TYPE_OUTPUT,
		.pixelformat = VIDEO_PIX_FMT_XRGB32,
		.width = 40U,
		.height = 24U,
	};
	zassert_ok(mpipe_func_server_vid_set_format(&tables, instance, &fmt));
	zassert_equal(fmt.pitch, 160U);
	zassert_equal(fmt.size, 160U * 24U);

	/* Outside the span, off the step, a pixel format of the other side, no side */
	fmt.width = 72U;
	zassert_equal(mpipe_func_server_vid_set_format(&tables, instance, &fmt),
		      -MPIPE_FUNC_ENOTSUP);
	fmt.width = 36U;
	zassert_equal(mpipe_func_server_vid_set_format(&tables, instance, &fmt),
		      -MPIPE_FUNC_ENOTSUP);
	fmt.width = 40U;
	fmt.pixelformat = VIDEO_PIX_FMT_JPEG;
	zassert_equal(mpipe_func_server_vid_set_format(&tables, instance, &fmt),
		      -MPIPE_FUNC_ENOTSUP);
	fmt.type = 0;
	zassert_equal(mpipe_func_server_vid_set_format(&tables, instance, &fmt), -EINVAL);

	/* What was refused did not replace what was applied */
	zassert_equal(slots[0].vid_out.width, 40U);
	zassert_equal(slots[0].vid_out.pixelformat, VIDEO_PIX_FMT_XRGB32);
}

/* A function that has its say on the formats */
ZTEST(test_func_server, test_formats_with_hooks)
{
	struct mpipe_func_vid_cap cap;
	struct mpipe_func_vid_cap other;
	struct mpipe_func_vid_format fmt = {
		.type = MPIPE_FUNC_VID_BUF_TYPE_OUTPUT,
		.pixelformat = VIDEO_PIX_FMT_RGB565,
		.width = 40U,
		.height = 24U,
	};
	uint32_t instance;
	uint16_t align;
	uint8_t min;

	zassert_ok(mpipe_func_server_open(&server, FUNC_HOOKS, &instance));

	zassert_ok(mpipe_func_server_vid_get_buf_caps(&server, instance, MPIPE_FUNC_PAD_SINK, &min,
						      &align));
	zassert_equal(min, 3);
	zassert_equal(align, 1);
	zassert_ok(mpipe_func_server_vid_get_buf_caps(&server, instance, MPIPE_FUNC_PAD_SRC, &min,
						      &align));
	zassert_equal(min, 1);
	zassert_equal(align, 64);

	/* The function added a line to the size the tables give */
	zassert_ok(mpipe_func_server_vid_set_format(&server, instance, &fmt));
	zassert_equal(fmt.pitch, 80U);
	zassert_equal(fmt.size, 80U * 25U);

	/* The function refuses a format the tables hold */
	fmt.width = 48U;
	zassert_equal(mpipe_func_server_vid_set_format(&server, instance, &fmt),
		      -MPIPE_FUNC_ENOTSUP);
	zassert_equal(mpipe_func_server_get_instance(&server, instance)->vid_out.width, 40U);

	/* The function answers the crossing itself */
	zassert_ok(mpipe_func_server_vid_get_caps(&server, instance, MPIPE_FUNC_PAD_SINK, 0, &cap));
	zassert_ok(mpipe_func_server_vid_transform_cap(&server, instance, MPIPE_FUNC_PAD_SRC, 0,
						       &cap, &other));
	zassert_equal(other.width_max, cap.width_max / 2U);
	zassert_equal(mpipe_func_server_vid_transform_cap(&server, instance, MPIPE_FUNC_PAD_SRC, 1,
							  &cap, &other),
		      -ENOENT);
	zassert_equal(mpipe_func_server_vid_transform_cap(&server, instance, 0, 0, &cap, &other),
		      -EINVAL);
}

/* The format calls on what is not a video function, and on no instance */
ZTEST(test_func_server, test_formats_refused)
{
	struct mpipe_func_vid_cap cap = {0};
	struct mpipe_func_vid_cap other;
	struct mpipe_func_vid_format fmt = {.type = MPIPE_FUNC_VID_BUF_TYPE_INPUT};
	uint32_t instance;
	uint16_t align;
	uint8_t min;

	zassert_equal(mpipe_func_server_vid_get_caps(&server, 0, MPIPE_FUNC_PAD_SINK, 0, &cap),
		      -EINVAL);
	zassert_equal(mpipe_func_server_vid_set_format(&server, 0, &fmt), -EINVAL);

	zassert_ok(mpipe_func_server_open(&server, FUNC_PLAIN, &instance));
	zassert_equal(mpipe_func_server_vid_get_buf_caps(&server, instance, MPIPE_FUNC_PAD_SINK,
							 &min, &align),
		      -MPIPE_FUNC_ENOTSUP);
	zassert_equal(
		mpipe_func_server_vid_get_caps(&server, instance, MPIPE_FUNC_PAD_SINK, 0, &cap),
		-MPIPE_FUNC_ENOTSUP);
	zassert_equal(mpipe_func_server_vid_set_format(&server, instance, &fmt),
		      -MPIPE_FUNC_ENOTSUP);
	zassert_equal(mpipe_func_server_vid_transform_cap(&server, instance, MPIPE_FUNC_PAD_SRC, 0,
							  &cap, &other),
		      -MPIPE_FUNC_ENOTSUP);
}
