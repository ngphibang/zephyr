/*
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <string.h>

#include <zephyr/fs/fs.h>
#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>

#include <zephyr/mpipe/mpipe_buffer.h>
#include <zephyr/mpipe/mpipe_dispatch.h>
#include <zephyr/mpipe/mpipe_dt.h>

#include <zephyr/mpipe/fs/mpipe_file_src.h>

LOG_MODULE_REGISTER(mpipe_file_src, CONFIG_MPIPE_LOG_LEVEL);

NET_BUF_POOL_FIXED_DEFINE(mpipe_fs_nb_pool, CONFIG_MPIPE_FS_NUM_BUFS, CONFIG_MPIPE_FS_BLOCK_SIZE,
			  sizeof(struct mpipe_buffer_meta), mpipe_buffer_destroy);

static int mpipe_file_src_set_property(struct mpipe_object *obj, uint32_t key, const void *val)
{
	struct mpipe_file_src *fsrc = (struct mpipe_file_src *)obj;
	int ret;

	switch (key) {
	case MPIPE_PROP_FS_SRC_PATH:
		fsrc->path = (const char *)val;
		return 0;
	case MPIPE_PROP_FS_SRC_BLOCKSIZE:
		if (POINTER_TO_UINT(val) == 0U) {
			return -EINVAL;
		}
		fsrc->blocksize = (uint32_t)POINTER_TO_UINT(val);
		return 0;
	default:
		ret = mpipe_src_set_property(obj, key, val);
		return ret;
	}
}

static int mpipe_file_src_get_property(struct mpipe_object *obj, uint32_t key, void *val)
{
	struct mpipe_file_src *fsrc = (struct mpipe_file_src *)obj;
	int ret;

	switch (key) {
	case MPIPE_PROP_FS_SRC_PATH:
		*(const char **)val = fsrc->path;
		return 0;
	case MPIPE_PROP_FS_SRC_BLOCKSIZE:
		*(uint32_t *)val = fsrc->blocksize;
		return 0;
	default:
		ret = mpipe_src_get_property(obj, key, val);
		return ret;
	}
}

/* Read into the pool an element downstream offers, or into the static one */
static int mpipe_file_src_decide_buffer_pool(struct mpipe_src *src, struct mpipe_dispatch *query)
{
	struct mpipe_file_src *fsrc = (struct mpipe_file_src *)src;

	/* Set on every negotiation: the offer of the last one may be gone */
	if (query->pool != NULL && query->pool->acquire_buffer != NULL) {
		int ret = mpipe_buffer_pool_adopt(query->pool, &query->pool_cfg);

		if (ret == 0) {
			src->pool = query->pool;
			return 0;
		}

		LOG_WRN("The offered pool refused %u buffers (%d): reading into its own",
			query->pool_cfg.min_buffers, ret);
	}

	src->pool = &fsrc->pool;

	/* Reading into the static pool: downstream must not hold more than it has */
	if (query->pool_cfg.min_buffers > CONFIG_MPIPE_FS_NUM_BUFS) {
		LOG_ERR("Downstream holds up to %u chunks, CONFIG_MPIPE_FS_NUM_BUFS=%u",
			query->pool_cfg.min_buffers, CONFIG_MPIPE_FS_NUM_BUFS);
		return -ENOBUFS;
	}

	return 0;
}

/* Read the next chunk of the file into a free buffer of the pool */
static int mpipe_file_src_fill(struct mpipe_src *src, struct net_buf *buf)
{
	struct mpipe_file_src *fsrc = (struct mpipe_file_src *)src;
	struct mpipe_buffer_meta *m = mpipe_buffer_get_meta(buf);
	ssize_t rd;

	if (!fsrc->file_open || fsrc->path == NULL) {
		return -EINVAL;
	}

	rd = fs_read(&fsrc->file, buf->data, MIN(fsrc->blocksize, buf->size));
	if (rd < 0) {
		return (int)rd;
	}

	m->bytes_used = (uint32_t)rd;
	m->pts = 0;
	buf->len = (uint32_t)rd;

	if (rd == 0) {
		LOG_INF("End of file");
		return -ENODATA;
	}

	return 0;
}

/* A free chunk of the static pool */
static int mpipe_file_src_pool_acquire_buffer(struct mpipe_buffer_pool *pool, struct net_buf **buf)
{
	struct mpipe_buffer_meta *m;

	__ASSERT_NO_MSG(buf != NULL);

	*buf = net_buf_alloc_len(&mpipe_fs_nb_pool, CONFIG_MPIPE_FS_BLOCK_SIZE, K_NO_WAIT);
	if (*buf == NULL) {
		return -ENOBUFS;
	}

	m = mpipe_buffer_get_meta(*buf);
	m->pool = pool;
	m->bytes_used = 0;
	m->pts = 0;
	m->driver_buf = NULL;
	m->priv = NULL;
	(*buf)->len = 0;

	return 0;
}

static int mpipe_file_src_pool_release_buffer(struct mpipe_buffer_pool *pool, struct net_buf *buf)
{
	ARG_UNUSED(pool);

	if (buf != NULL) {
		struct mpipe_buffer_meta *m = mpipe_buffer_get_meta(buf);

		if (m != NULL) {
			m->bytes_used = 0;
			m->pts = 0;
			m->driver_buf = NULL;
			m->priv = NULL;
		}

		buf->len = 0;
	}

	return 0;
}

static int mpipe_file_src_change_state(struct mpipe_element *self,
				       enum mpipe_state_change transition)
{
	struct mpipe_file_src *fsrc = (struct mpipe_file_src *)self;
	int ret;

	/* Reuse base mpipe_src negotiation/pool start behavior */
	ret = mpipe_src_change_state(self, transition);
	if (ret != 0) {
		return ret;
	}

	switch (transition) {
	case MPIPE_STATE_CHANGE_READY_TO_PAUSED:
		if (fsrc->path == NULL) {
			LOG_ERR("No file path set");
			return -EINVAL;
		}

		fs_file_t_init(&fsrc->file);
		ret = fs_open(&fsrc->file, fsrc->path, FS_O_READ);
		if (ret != 0) {
			LOG_ERR("Failed to open file: %s (%d)", fsrc->path, ret);
			return ret;
		}
		fsrc->file_open = true;
		LOG_DBG("File is open");
		break;
	case MPIPE_STATE_CHANGE_PAUSED_TO_READY:
		if (fsrc->file_open) {
			(void)fs_close(&fsrc->file);
			fsrc->file_open = false;
			LOG_DBG("File is closed");
		}
		break;
	default:
		break;
	}

	return 0;
}

int mpipe_file_src_init(struct mpipe_file_src *fsrc, uint8_t id)
{
	__ASSERT_NO_MSG(fsrc != NULL);

	struct mpipe_element *self = &fsrc->src.element;
	struct mpipe_src *src = &fsrc->src;
	int ret = mpipe_src_init(src, id);

	if (ret != 0) {
		return ret;
	}

	mpipe_element_set_name(self, "file_src");

	self->object.set_property = mpipe_file_src_set_property;
	self->object.get_property = mpipe_file_src_get_property;
	self->change_state = mpipe_file_src_change_state;

	src->decide_buffer_pool = mpipe_file_src_decide_buffer_pool;
	src->fill = mpipe_file_src_fill;
	src->pool = &fsrc->pool;

	mpipe_buffer_pool_init(&fsrc->pool);

	fsrc->path = NULL;
	fsrc->file_open = false;
	fsrc->blocksize = CONFIG_MPIPE_FS_BLOCK_SIZE;
	const struct mpipe_buffer_pool_config pool_req = {.size = CONFIG_MPIPE_FS_BLOCK_SIZE};

	(void)mpipe_buffer_pool_set_req_config(&fsrc->pool, &pool_req);
	fsrc->pool.acquire_buffer = mpipe_file_src_pool_acquire_buffer;
	fsrc->pool.release_buffer = mpipe_file_src_pool_release_buffer;

	return 0;
}

#define DT_DRV_COMPAT zephyr_mpipe_file_src

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)
struct mpipe_file_src_dt_config {
	const char *path;
	/* 0 keeps the default */
	uint32_t block_size;
};

static int mpipe_file_src_dt_init(const struct mpipe_dt_element *dt)
{
	const struct mpipe_file_src_dt_config *config = dt->config;
	int ret = mpipe_file_src_init((struct mpipe_file_src *)dt->element, dt->id);

	if (ret != 0) {
		return ret;
	}

	ret = mpipe_object_set_properties(&dt->element->object, MPIPE_PROP_FS_SRC_PATH,
					  config->path, MPIPE_PROP_LIST_END);
	if (ret != 0 || config->block_size == 0U) {
		return ret;
	}

	return mpipe_object_set_properties(&dt->element->object, MPIPE_PROP_FS_SRC_BLOCKSIZE,
					   MPIPE_PROP_INT(config->block_size), MPIPE_PROP_LIST_END);
}

#define MPIPE_FILE_SRC_DT_DEFINE(inst)                                                             \
	static struct mpipe_file_src mpipe_file_src_##inst;                                        \
	static const struct mpipe_file_src_dt_config mpipe_file_src_dt_config_##inst = {           \
		.path = DT_INST_PROP(inst, path),                                                  \
		.block_size = DT_INST_PROP_OR(inst, block_size, 0),                                \
	};                                                                                         \
	MPIPE_DT_INST_ELEMENT_DEFINE(inst, &mpipe_file_src_##inst, mpipe_file_src_dt_init,         \
				     &mpipe_file_src_dt_config_##inst);

DT_INST_FOREACH_STATUS_OKAY(MPIPE_FILE_SRC_DT_DEFINE)
#endif
