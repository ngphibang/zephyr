/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Server of a video transform client: decodes the JPEG frames the
 * pipeline on the other core hands over by address into RGB565.
 *
 * This core does not run the Multimedia Pipeline. A function server answers
 * the calls of the client element: the application gives it the formats of
 * its function and the function that processes one buffer.
 */

#include <stdint.h>

#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include <zephyr/video/formats.h>

#include <zephyr/mpipe/erpc/mpipe_erpc_func_server.h>

#include <JPEGDEC.h>

#if defined(CONFIG_JPEG_DEC_REMOTE_ERPC_C_SETUP)
#include <zephyr/cache.h>

#include <zephyr/mpipe/erpc/mpipe_erpc_func_c_server.h>

#include "erpc_mbf_setup.h"
#include "erpc_server_setup.h"
#include "erpc_transport_setup.h"
#include "c_mpipe_stream_server.h"
#include "c_mpipe_vid_format_server.h"
#endif

/* The endpoint of the video transform client on the other core */
#define JPEG_DEC_ENDPOINT "mpipe_vid_transform"

/* Client elements the server can run the decoder for */
#define JPEG_DEC_MAX_INSTANCES 2U

#define JPEG_DEC_SIZE_MIN  64U
#define JPEG_DEC_SIZE_MAX  8192U
#define JPEG_DEC_SIZE_STEP 16U

#define JPEG_DEC_CAP(pixfmt, bpp, is_compressed)                                                   \
	{                                                                                          \
		.pixelformat = (pixfmt),                                                           \
		.width_min = JPEG_DEC_SIZE_MIN,                                                    \
		.width_max = JPEG_DEC_SIZE_MAX,                                                    \
		.height_min = JPEG_DEC_SIZE_MIN,                                                   \
		.height_max = JPEG_DEC_SIZE_MAX,                                                   \
		.width_step = JPEG_DEC_SIZE_STEP,                                                  \
		.height_step = JPEG_DEC_SIZE_STEP,                                                 \
		.bits_per_pixel = (bpp),                                                           \
		.compressed = (is_compressed),                                                     \
	}

/* The calls are answered one at a time: one decoder serves every instance */
static JPEGIMAGE jpg;

/*
 * The one thing written for the pipeline of the other core: decode the frame
 * it hands over. The function server has checked the call and takes care of
 * the cache around the two buffers.
 */
static int jpeg_dec_process(struct mpipe_func_instance *inst, const void *in, uint32_t in_size,
			    void *out, uint32_t out_capacity, uint32_t *out_size)
{
	uint32_t size;

	if (in == NULL || out == NULL) {
		return -MPIPE_FUNC_EINVAL;
	}

	if (JPEGDEC_openRAM(&jpg, (uint8_t *)(uintptr_t)in, (int)in_size, NULL) == 0) {
		printk("JPEG open failed\n");
		return -MPIPE_FUNC_EINVAL;
	}

	/* The output is RGB565: two bytes per pixel */
	size = (uint32_t)JPEGDEC_getWidth(&jpg) * (uint32_t)JPEGDEC_getHeight(&jpg) * 2U;

	/* The format the client element applied is in the instance */
	if (inst->vid_out.pixelformat != VIDEO_PIX_FMT_RGB565 || size > out_capacity) {
		JPEGDEC_close(&jpg);
		return -MPIPE_FUNC_ENOTSUP;
	}

	JPEGDEC_setFramebuffer(&jpg, out);
	JPEGDEC_setPixelType(&jpg, JPEGD_PIXEL_RGB565_LE);

	if (JPEGDEC_decode(&jpg, 0, 0, 0) == 0) {
		printk("JPEG decode failed\n");
		JPEGDEC_close(&jpg);
		return -MPIPE_FUNC_EINVAL;
	}

	JPEGDEC_close(&jpg);

	*out_size = size;

	return 0;
}

#if defined(CONFIG_JPEG_DEC_REMOTE_ERPC_C_SETUP)
/* The frames live in memory the other core writes and reads: bypass this core's cache */
static void jpeg_dec_invalidate(void *addr, uint32_t size)
{
	(void)sys_cache_data_invd_range(addr, size);
}

static void jpeg_dec_flush(void *addr, uint32_t size)
{
	(void)sys_cache_data_flush_range(addr, size);
}

/*
 * What an application does itself on a core that does not run Zephyr: the
 * cache of its core, the transport and the server of eRPC, and the loop.
 */
static int jpeg_dec_serve(struct mpipe_func_server *server)
{
	erpc_transport_t transport;
	erpc_server_t erpc_server;
	erpc_status_t status;

	server->invalidate = jpeg_dec_invalidate;
	server->flush = jpeg_dec_flush;
	mpipe_erpc_func_c_server_bind(server);

	transport = erpc_transport_zephyr_ipc_remote_init(JPEG_DEC_ENDPOINT, 0);
	if (transport == NULL) {
		return -MPIPE_FUNC_EINVAL;
	}

	erpc_server = erpc_server_init(transport, erpc_mbf_ipc_service_init(transport));
	erpc_add_service_to_server(erpc_server, create_MpipeStream_service());
	erpc_add_service_to_server(erpc_server, create_MpipeVidFormat_service());

	do {
		status = erpc_server_poll(erpc_server);
	} while (status == kErpcStatus_Success);

	return -(int)status;
}
#else
static int jpeg_dec_serve(struct mpipe_func_server *server)
{
	return mpipe_erpc_func_server_run(server, NULL, JPEG_DEC_ENDPOINT);
}
#endif

int main(void)
{
	/* One byte per pixel bounds the MJPEG frames this sample plays */
	static const struct mpipe_func_vid_cap in_caps[] = {
		JPEG_DEC_CAP(VIDEO_PIX_FMT_JPEG, 8U, true),
	};
	static const struct mpipe_func_vid_cap out_caps[] = {
		JPEG_DEC_CAP(VIDEO_PIX_FMT_RGB565, 16U, false),
	};
	static const struct mpipe_func_vid jpeg_dec_vid = {
		.in_caps = in_caps,
		.num_in_caps = ARRAY_SIZE(in_caps),
		.out_caps = out_caps,
		.num_out_caps = ARRAY_SIZE(out_caps),
	};
	/* A client element opens function 0, the only one, and gets an instance */
	static const struct mpipe_func functions[] = {
		{
			.process = jpeg_dec_process,
			.vid = &jpeg_dec_vid,
			.max_instances = JPEG_DEC_MAX_INSTANCES,
		},
	};
	static struct mpipe_func_instance instances[JPEG_DEC_MAX_INSTANCES];
	static struct mpipe_func_server server;
	int ret;

	printk("Remote started\n");

	mpipe_func_server_init(&server, functions, ARRAY_SIZE(functions), instances,
			       ARRAY_SIZE(instances));

	/* Answers the calls of the client elements: returns on an error only */
	ret = jpeg_dec_serve(&server);
	printk("No longer serving (%d)\n", ret);

	return 0;
}
