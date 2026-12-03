/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Function server: the server of client elements on a core without the
 *        Multimedia Pipeline.
 */

#ifndef ZEPHYR_INCLUDE_MPIPE_ERPC_MPIPE_FUNC_SERVER_H_
#define ZEPHYR_INCLUDE_MPIPE_ERPC_MPIPE_FUNC_SERVER_H_

/**
 * @defgroup mpipe_func_server Function server
 * @ingroup mpipe
 * @brief Answer the calls of client elements with functions of the application.
 *
 * A client element hands its work to a server on another core. When that core
 * runs the Multimedia Pipeline, the server is a pipeline. When it does not,
 * the server is a function server: the application gives a table of functions,
 * each with the formats it takes and gives and the callback that processes one
 * buffer, and the function server answers every call of the client elements
 * with it. It keeps what each client element opened, checks what comes in, and
 * handles the cache around the buffers.
 *
 * A function is one of three kinds, told by the buffers its client element
 * gives: a transform gets an input and an output buffer, a sink an input
 * only, a source an output only. Several client elements may open the same
 * function; each gets an instance with a state of its own.
 *
 * A function server answers one call at a time and is not reentrant: all its
 * calls come from one thread. Functions that must work at the same time go in
 * two function servers, each behind a connection and a thread of its own.
 *
 * This code needs no kernel and no header but those of the C library, so it
 * also builds for a core that does not run Zephyr. What carries the calls from
 * the other core is not here: see mpipe_erpc_func_server_run() for eRPC on
 * Zephyr.
 *
 * @{
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @name Error numbers
 *
 * What a function and the function server return, negated. The numbers are
 * those of the core of the client elements, which reads them: the
 * <tt>errno.h</tt> of the server's core may give other values to these names.
 * @{
 */
/** No such function, or past the last entry of an enumeration */
#define MPIPE_FUNC_ENOENT   2
/** A source has no buffer yet: the client element asks again */
#define MPIPE_FUNC_EAGAIN   11
/** The function has no instance left */
#define MPIPE_FUNC_EBUSY    16
/** Wrong instance, or arguments the function cannot work with */
#define MPIPE_FUNC_EINVAL   22
/** The stream of a source ended */
#define MPIPE_FUNC_ENODATA  61
/** The output does not fit in the buffer */
#define MPIPE_FUNC_EMSGSIZE 122
/** The function does not support what was asked */
#define MPIPE_FUNC_ENOTSUP  134
/** @} */

/**
 * @brief State transition of a client element
 *
 * The client element tells its server every transition it goes through but
 * READY to PAUSED: it opens its function and applies its format then.
 */
enum mpipe_func_state_change {
	/** READY to PAUSED, never received */
	MPIPE_FUNC_STATE_CHANGE_READY_TO_PAUSED = 1,
	/** PAUSED to READY: the stream stops, a new format may follow */
	MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_READY = 4,
	/** PAUSED to PLAYING: the buffers start to come */
	MPIPE_FUNC_STATE_CHANGE_PAUSED_TO_PLAYING = 6,
	/** PLAYING to PAUSED: the buffers stop */
	MPIPE_FUNC_STATE_CHANGE_PLAYING_TO_PAUSED = 9,
};

/**
 * @brief Side of a function, named after the pad of its client element
 */
enum mpipe_func_pad {
	/** The output of the function, the source pad of the element */
	MPIPE_FUNC_PAD_SRC = 1,
	/** The input of the function, the sink pad of the element */
	MPIPE_FUNC_PAD_SINK = 2,
};

/**
 * @brief Side of a video format, with the values of the video API
 */
enum mpipe_func_vid_buf_type {
	/** Format of the input of the function */
	MPIPE_FUNC_VID_BUF_TYPE_INPUT = 1,
	/** Format of the output of the function */
	MPIPE_FUNC_VID_BUF_TYPE_OUTPUT = 2,
};

/**
 * @brief Video formats a function supports on one side, as a span of sizes
 */
struct mpipe_func_vid_cap {
	/** Pixel format, a FourCC of the video API */
	uint32_t pixelformat;
	/** Smallest width in pixels */
	uint32_t width_min;
	/** Largest width in pixels */
	uint32_t width_max;
	/** Smallest height in pixels */
	uint32_t height_min;
	/** Largest height in pixels */
	uint32_t height_max;
	/** Step between two widths, 0 or 1 for any width of the span */
	uint16_t width_step;
	/** Step between two heights, 0 or 1 for any height of the span */
	uint16_t height_step;
	/**
	 * Bits a pixel takes, which gives the size of a buffer. For a
	 * compressed format, the number that bounds the size of a frame.
	 */
	uint8_t bits_per_pixel;
	/** Compressed format: its buffers have no pitch */
	bool compressed;
};

/**
 * @brief Video format a client element applies
 */
struct mpipe_func_vid_format {
	/** Side the format is for, an @ref mpipe_func_vid_buf_type */
	uint8_t type;
	/** Pixel format, a FourCC of the video API */
	uint32_t pixelformat;
	/** Width in pixels */
	uint32_t width;
	/** Height in pixels */
	uint32_t height;
	/** Bytes per line, set by the function server */
	uint32_t pitch;
	/** Size of a buffer in bytes, set by the function server */
	uint32_t size;
};

struct mpipe_func;
struct mpipe_func_instance;

/**
 * @brief Video side of a function: what it takes and what it gives
 *
 * A function that has no input, a source, gives no input formats, and one
 * that has no output, a sink, no output formats.
 *
 * A capability may hold a span of sizes. The pipeline of the client element
 * then settles on one, and when nothing in it asks for a size, as downstream
 * of a source, on the smallest. A function that has one frame size gives a
 * span of that one value.
 */
struct mpipe_func_vid {
	/** Formats of the input */
	const struct mpipe_func_vid_cap *in_caps;
	/** Formats of the output */
	const struct mpipe_func_vid_cap *out_caps;
	/** Number of formats of the input */
	uint8_t num_in_caps;
	/** Number of formats of the output */
	uint8_t num_out_caps;
	/** Input buffers the function needs at least, 0 for one */
	uint8_t in_min_buffers;
	/** Output buffers the function needs at least, 0 for one */
	uint8_t out_min_buffers;
	/** Alignment the input buffers need in bytes, 0 for none */
	uint16_t in_align;
	/** Alignment the output buffers need in bytes, 0 for none */
	uint16_t out_align;
	/**
	 * @brief Look at a format before it is applied, optional
	 *
	 * Called once the function server has found the format in the tables
	 * and set its pitch and size. The function may change these two, and
	 * may refuse the format.
	 *
	 * @param inst Instance of the client element.
	 * @param[in,out] fmt The format.
	 *
	 * @retval 0 The format is applied.
	 * @return A negated error number to refuse it.
	 */
	int (*set_format)(struct mpipe_func_instance *inst, struct mpipe_func_vid_format *fmt);
	/**
	 * @brief Cross a capability to the other side of the function, optional
	 *
	 * Without it, the function server answers that the function keeps the
	 * sizes and gives each pixel format of the other side, as a decoder or
	 * a converter does. A function that changes the sizes answers here.
	 *
	 * @param inst Instance of the client element.
	 * @param to Side to cross the capability to.
	 * @param ind Zero-based index of the answer.
	 * @param cap Capability on the opposite side of @p to.
	 * @param[out] other Answer number @p ind.
	 *
	 * @retval 0 Success.
	 * @retval -MPIPE_FUNC_ENOENT Past the last answer
	 */
	int (*transform_cap)(struct mpipe_func_instance *inst, enum mpipe_func_pad to, uint16_t ind,
			     const struct mpipe_func_vid_cap *cap,
			     struct mpipe_func_vid_cap *other);
};

/**
 * @brief One function client elements can open
 */
struct mpipe_func {
	/**
	 * @brief Process one buffer
	 *
	 * The function server has checked the instance, and has made what the
	 * other core wrote in the input readable by this core. It makes what
	 * the function wrote in the output readable by the other core after.
	 *
	 * The buffers of a video function are in the formats the client
	 * element applied, found in @ref mpipe_func_instance.vid_in and
	 * @ref mpipe_func_instance.vid_out. The function produces that output
	 * format, whatever else its tables hold.
	 *
	 * @param inst Instance of the client element.
	 * @param in Input buffer, NULL when the client element is a source.
	 * @param in_size Number of valid bytes in the input buffer.
	 * @param out Output buffer, NULL when the client element is a sink.
	 * @param out_capacity Size of the output buffer in bytes.
	 * @param[out] out_size Number of bytes written to the output buffer,
	 *                      0 when the function gives nothing for this
	 *                      input. It is 0 when the function is called.
	 *
	 * @retval 0 Success.
	 * @retval -MPIPE_FUNC_EAGAIN For a source, no buffer yet. The client
	 *         element asks again at once, so the function first waits
	 *         for its next buffer, for a bounded time: some tens of
	 *         milliseconds, since a stop of the element waits for the
	 *         call.
	 * @retval -MPIPE_FUNC_ENODATA For a source, the stream ended
	 * @return Another negated error number, which fails the stream.
	 */
	int (*process)(struct mpipe_func_instance *inst, const void *in, uint32_t in_size,
		       void *out, uint32_t out_capacity, uint32_t *out_size);
	/**
	 * @brief Prepare an instance for a client element, optional
	 *
	 * The place to give the instance its own state, in
	 * @ref mpipe_func_instance.user.
	 *
	 * @param inst The instance, which the client element just opened.
	 *
	 * @retval 0 Success.
	 * @return A negated error number: the client element then fails to start.
	 */
	int (*open)(struct mpipe_func_instance *inst);
	/**
	 * @brief Follow a state transition of the client element, optional
	 *
	 * @param inst Instance of the client element.
	 * @param transition The transition the element goes through.
	 *
	 * @retval 0 Success.
	 * @return A negated error number: the transition of the element fails.
	 */
	int (*set_state)(struct mpipe_func_instance *inst, enum mpipe_func_state_change transition);
	/**
	 * @brief End the stream, optional
	 *
	 * The call carries no buffer: what the function still holds cannot be
	 * given to the client element any more.
	 *
	 * @param inst Instance of the client element.
	 *
	 * @retval 0 Success.
	 * @return A negated error number.
	 */
	int (*eos)(struct mpipe_func_instance *inst);
	/** Video formats of the function, NULL when it is not a video function */
	const struct mpipe_func_vid *vid;
	/** Client elements that can have the function open, 0 for no limit of its own */
	uint8_t max_instances;
};

/**
 * @brief What the function server keeps for one client element
 */
struct mpipe_func_instance {
	/** The function the client element opened, NULL while the instance is free */
	const struct mpipe_func *func;
	/** State of the function for this client element, the function's own */
	void *user;
	/** Video format of the input, as the client element applied it */
	struct mpipe_func_vid_format vid_in;
	/** Video format of the output, as the client element applied it */
	struct mpipe_func_vid_format vid_out;
};

/**
 * @brief Function server
 */
struct mpipe_func_server {
	/** The functions: a client element opens function @c n to reach entry @c n */
	const struct mpipe_func *functions;
	/** The instances, one for each client element that can be served */
	struct mpipe_func_instance *instances;
	/** Number of functions */
	uint32_t num_functions;
	/** Number of instances */
	uint32_t num_instances;
	/**
	 * Make what the other core wrote readable by this one: drop the range
	 * from the data cache. Set by what carries the calls, NULL for none.
	 */
	void (*invalidate)(void *addr, uint32_t size);
	/**
	 * Make what this core wrote readable by the other one: write the range
	 * out of the data cache. Set by what carries the calls, NULL for none.
	 */
	void (*flush)(void *addr, uint32_t size);
};

/**
 * @brief Initialize a function server
 *
 * @param server Server to initialize.
 * @param functions The functions, which must remain valid.
 * @param num_functions Number of functions.
 * @param instances Storage for the instances, which must remain valid. Its
 *                  size bounds the client elements the server runs.
 * @param num_instances Number of instances.
 */
void mpipe_func_server_init(struct mpipe_func_server *server, const struct mpipe_func *functions,
			    uint32_t num_functions, struct mpipe_func_instance *instances,
			    uint32_t num_instances);

/**
 * @brief Open a function for a client element
 *
 * A function stays open for the life of the server: the client elements have
 * no call that closes one.
 *
 * @param server The server.
 * @param function Number of the function.
 * @param[out] instance What the client element names in every later call.
 *
 * @retval 0 Success.
 * @retval -MPIPE_FUNC_ENOENT The server has no such function
 * @retval -MPIPE_FUNC_EBUSY As many client elements as the function or the
 *         server accepts have it open
 * @return The negated error number of the open callback of the function
 */
int mpipe_func_server_open(struct mpipe_func_server *server, uint32_t function, uint32_t *instance);

/**
 * @brief Get an instance
 *
 * @param server The server.
 * @param instance Instance a client element opened.
 *
 * @return The instance, NULL when no client element opened @p instance.
 */
struct mpipe_func_instance *mpipe_func_server_get_instance(struct mpipe_func_server *server,
							   uint32_t instance);

/**
 * @brief Process one buffer of a client element
 *
 * @param server The server.
 * @param instance Instance the client element opened.
 * @param in_buf Address of the input buffer, 0 when the client is a source.
 * @param in_size Number of valid bytes in the input buffer.
 * @param out_buf Address of the output buffer, 0 when the client is a sink.
 * @param out_capacity Size of the output buffer in bytes.
 * @param[out] out_size Number of bytes written to the output buffer, 0 when
 *                      the function gave nothing. May be NULL when the client
 *                      is a sink.
 *
 * @retval 0 Success.
 * @retval -MPIPE_FUNC_EINVAL No client element opened @p instance, no buffer
 *         at all, or an output buffer smaller than the format applied
 * @retval -MPIPE_FUNC_EMSGSIZE The function wrote more than the output buffer holds
 * @return The negated error number of the process callback of the function
 */
int mpipe_func_server_process(struct mpipe_func_server *server, uint32_t instance, uintptr_t in_buf,
			      uint32_t in_size, uintptr_t out_buf, uint32_t out_capacity,
			      uint32_t *out_size);

/**
 * @brief Take the function of a client element through a state transition
 *
 * @param server The server.
 * @param instance Instance the client element opened.
 * @param transition The transition, an @ref mpipe_func_state_change.
 *
 * @retval 0 Success, also when the function has no callback for it.
 * @retval -MPIPE_FUNC_EINVAL No client element opened @p instance, or unknown transition
 * @return The negated error number of the callback of the function
 */
int mpipe_func_server_set_state(struct mpipe_func_server *server, uint32_t instance,
				uint8_t transition);

/**
 * @brief End the stream of the function of a client element
 *
 * @param server The server.
 * @param instance Instance the client element opened.
 *
 * @retval 0 Success, also when the function has no callback for it.
 * @retval -MPIPE_FUNC_EINVAL No client element opened @p instance
 * @return The negated error number of the callback of the function
 */
int mpipe_func_server_eos(struct mpipe_func_server *server, uint32_t instance);

/**
 * @brief What the buffers of a video client element must satisfy
 *
 * @param server The server.
 * @param instance Instance the client element opened.
 * @param direction Side the buffers go through, an @ref mpipe_func_pad.
 * @param[out] min_buffers Number of buffers the function needs at least.
 * @param[out] buf_align Alignment the buffers need in bytes, 1 for none.
 *
 * @retval 0 Success.
 * @retval -MPIPE_FUNC_EINVAL No client element opened @p instance, or unknown side
 * @retval -MPIPE_FUNC_ENOTSUP The function is not a video function
 */
int mpipe_func_server_vid_get_buf_caps(struct mpipe_func_server *server, uint32_t instance,
				       uint8_t direction, uint8_t *min_buffers,
				       uint16_t *buf_align);

/**
 * @brief One video format capability of a side of a function
 *
 * @param server The server.
 * @param instance Instance the client element opened.
 * @param direction Side of the capability, an @ref mpipe_func_pad.
 * @param ind Zero-based index of the capability.
 * @param[out] cap The capability.
 *
 * @retval 0 Success.
 * @retval -MPIPE_FUNC_ENOENT Past the last capability
 * @retval -MPIPE_FUNC_EINVAL No client element opened @p instance, or unknown side
 * @retval -MPIPE_FUNC_ENOTSUP The function is not a video function
 */
int mpipe_func_server_vid_get_caps(struct mpipe_func_server *server, uint32_t instance,
				   uint8_t direction, uint8_t ind, struct mpipe_func_vid_cap *cap);

/**
 * @brief Apply the video format of a client element
 *
 * The format must be inside one of the capabilities of its side. Its pitch
 * and size are set from the bits per pixel of that capability, and the
 * function may then look at it. The format is kept in the instance.
 *
 * @param server The server.
 * @param instance Instance the client element opened.
 * @param[in,out] fmt The format; its pitch and size are set on return.
 *
 * @retval 0 Success.
 * @retval -MPIPE_FUNC_EINVAL No client element opened @p instance, or unknown side
 * @retval -MPIPE_FUNC_ENOTSUP The function does not support the format, or
 *         is not a video function
 * @return The negated error number of the callback of the function
 */
int mpipe_func_server_vid_set_format(struct mpipe_func_server *server, uint32_t instance,
				     struct mpipe_func_vid_format *fmt);

/**
 * @brief Cross a video format capability to the other side of a function
 *
 * @param server The server.
 * @param instance Instance the client element opened.
 * @param direction Side to cross the capability to, an @ref mpipe_func_pad.
 * @param ind Zero-based index of the answer.
 * @param cap Capability on the opposite side of @p direction.
 * @param[out] other Answer number @p ind.
 *
 * @retval 0 Success.
 * @retval -MPIPE_FUNC_ENOENT Past the last answer, or the function does not
 *         support @p cap
 * @retval -MPIPE_FUNC_EINVAL No client element opened @p instance, or unknown side
 * @retval -MPIPE_FUNC_ENOTSUP The function is not a video function
 */
int mpipe_func_server_vid_transform_cap(struct mpipe_func_server *server, uint32_t instance,
					uint8_t direction, uint16_t ind,
					const struct mpipe_func_vid_cap *cap,
					struct mpipe_func_vid_cap *other);

#ifdef __cplusplus
}
#endif

/** @} */

#endif /* ZEPHYR_INCLUDE_MPIPE_ERPC_MPIPE_FUNC_SERVER_H_ */
