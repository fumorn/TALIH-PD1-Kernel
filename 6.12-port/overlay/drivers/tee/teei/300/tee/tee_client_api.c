// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2015-2016, Linaro Limited
 * Copyright (c) 2015-2019, MICROTRUST Incorporated
 *
 */
#include <linux/err.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <tee_client_api.h>
#include <tee_drv.h>

#define IMSG_TAG "[tz_driver]"
#include <imsg_log.h>
#include "tee_private.h"

#define DEFAULT_CAPABILITY "bta_loader"

static DEFINE_MUTEX(teec_mutex);

static int teec_match(struct tee_ioctl_version_data *vers, const void *data)
{
	return (vers->gen_caps & TEE_GEN_CAP_GP) &&
	       !(vers->gen_caps & TEE_GEN_CAP_PRIVILEGED);
}

static TEEC_Result teec_error(int err)
{
	return err == -ENOMEM ? TEEC_ERROR_OUT_OF_MEMORY : TEEC_ERROR_GENERIC;
}

TEEC_Result TEEC_InitializeContext(const char *name, struct TEEC_Context *ctx)
{
	struct tee_context *tee;

	if (!ctx)
		return TEEC_ERROR_BAD_PARAMETERS;
	ctx->tee = NULL;
	tee = tee_client_open_context(NULL, teec_match, NULL, NULL);
	if (IS_ERR(tee)) {
		if (PTR_ERR(tee) == -ENOENT)
			return TEEC_ERROR_ITEM_NOT_FOUND;
		return teec_error(PTR_ERR(tee));
	}
	if (tee->teedev->desc->flags & TEE_DESC_PRIVILEGED) {
		tee_client_close_context(tee);
		return TEEC_ERROR_ACCESS_DENIED;
	}
	strscpy((char *)tee->hostname,
		name && !strcmp(name, "tta") ? "tta" : DEFAULT_CAPABILITY,
		sizeof(tee->hostname));
	ctx->tee = tee;
	return TEEC_SUCCESS;
}
EXPORT_SYMBOL(TEEC_InitializeContext);

void TEEC_FinalizeContext(struct TEEC_Context *ctx)
{
	if (!ctx || !ctx->tee)
		return;
	tee_client_close_context(ctx->tee);
	ctx->tee = NULL;
}
EXPORT_SYMBOL(TEEC_FinalizeContext);

static TEEC_Result teec_alloc(struct TEEC_Context *ctx,
			      struct TEEC_SharedMemory *shm, bool registered)
{
	struct tee_shm *mem;

	if (!ctx || !ctx->tee || !shm || !shm->flags ||
	    (shm->flags & ~(TEEC_MEM_INPUT | TEEC_MEM_OUTPUT)) ||
	    (registered && shm->size && !shm->buffer))
		return TEEC_ERROR_BAD_PARAMETERS;

	shm->priv = NULL;
	if (shm->size > SIZE_MAX - (PAGE_SIZE - 1))
		return TEEC_ERROR_OUT_OF_MEMORY;
	/* Keep payloads out of the single private page used for Soter messages. */
	mem = isee_shm_alloc(ctx->tee, shm->size ?: 8,
			     TEE_SHM_MAPPED | TEE_SHM_DMA_BUF);
	if (IS_ERR(mem))
		return teec_error(PTR_ERR(mem));
	shm->priv = mem;
	shm->shadow_buffer = registered ? mem->kaddr : NULL;
	if (!registered)
		shm->buffer = mem->kaddr;
	return TEEC_SUCCESS;
}

TEEC_Result TEEC_RegisterSharedMemory(struct TEEC_Context *ctx,
				      struct TEEC_SharedMemory *shm)
{
	return teec_alloc(ctx, shm, true);
}
EXPORT_SYMBOL(TEEC_RegisterSharedMemory);

TEEC_Result TEEC_RegisterSharedMemoryFileDescriptor(struct TEEC_Context *ctx,
						struct TEEC_SharedMemory *shm,
						int fd)
{
	if (!ctx || !ctx->tee || !shm || fd < 0 || !shm->flags ||
	    (shm->flags & ~(TEEC_MEM_INPUT | TEEC_MEM_OUTPUT)))
		return TEEC_ERROR_BAD_PARAMETERS;
	return TEEC_ERROR_NOT_SUPPORTED;
}
EXPORT_SYMBOL(TEEC_RegisterSharedMemoryFileDescriptor);

TEEC_Result TEEC_AllocateSharedMemory(struct TEEC_Context *ctx,
				      struct TEEC_SharedMemory *shm)
{
	return teec_alloc(ctx, shm, false);
}
EXPORT_SYMBOL(TEEC_AllocateSharedMemory);

void TEEC_ReleaseSharedMemory(struct TEEC_SharedMemory *shm)
{
	if (!shm || !shm->priv)
		return;
	isee_shm_free(shm->priv);
	shm->priv = NULL;
	if (!shm->shadow_buffer)
		shm->buffer = NULL;
	shm->shadow_buffer = NULL;
}
EXPORT_SYMBOL(TEEC_ReleaseSharedMemory);

static TEEC_Result teec_registered_param(struct TEEC_Context *ctx, u32 type,
					struct TEEC_RegisteredMemoryReference *ref,
					struct tee_param *param)
{
	struct TEEC_SharedMemory *shm = ref->parent;
	size_t offset, size;
	u32 flags;

	if (!shm || !shm->priv || shm->priv->ctx != ctx->tee ||
	    shm->size > shm->priv->size)
		return TEEC_ERROR_BAD_PARAMETERS;
	if (type == TEEC_MEMREF_WHOLE) {
		flags = shm->flags;
		offset = 0;
		size = shm->size;
	} else {
		flags = type & (TEEC_MEM_INPUT | TEEC_MEM_OUTPUT);
		offset = ref->offset;
		size = ref->size;
	}
	if (!flags || (flags & ~(TEEC_MEM_INPUT | TEEC_MEM_OUTPUT)) ||
	    (flags & shm->flags) != flags || offset > shm->size ||
	    size > shm->size - offset)
		return TEEC_ERROR_BAD_PARAMETERS;
	if (shm->shadow_buffer && size && (flags & TEEC_MEM_INPUT))
		memcpy((char *)shm->shadow_buffer + offset,
		       (char *)shm->buffer + offset, size);

	param->attr = TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT + flags - 1;
	param->u.memref.shm = shm->priv;
	/* Soter needs an in-object address even for an empty end slice. */
	param->u.memref.shm_offs = offset == shm->priv->size ? 0 : offset;
	param->u.memref.size = size;
	return TEEC_SUCCESS;
}

struct teec_params {
	struct tee_param params[TEEC_CONFIG_PAYLOAD_REF_COUNT];
	struct TEEC_SharedMemory temps[TEEC_CONFIG_PAYLOAD_REF_COUNT];
};

static TEEC_Result teec_prepare(struct TEEC_Context *ctx,
				struct TEEC_Operation *op, struct teec_params *args)
{
	size_t i;

	if (!op)
		return TEEC_SUCCESS;
	for (i = 0; i < TEEC_CONFIG_PAYLOAD_REF_COUNT; i++) {
		struct tee_param *p = &args->params[i];
		struct TEEC_SharedMemory *tmp = &args->temps[i];
		union TEEC_Parameter *src = &op->params[i];
		u32 type = TEEC_PARAM_TYPE_GET(op->paramTypes, i);
		TEEC_Result res;

		switch (type) {
		case TEEC_NONE:
			break;
		case TEEC_VALUE_INPUT:
		case TEEC_VALUE_INOUT:
			p->u.value.a = src->value.a;
			p->u.value.b = src->value.b;
			fallthrough;
		case TEEC_VALUE_OUTPUT:
			p->attr = type;
			break;
		case TEEC_MEMREF_TEMP_INPUT:
		case TEEC_MEMREF_TEMP_OUTPUT:
		case TEEC_MEMREF_TEMP_INOUT:
			if (src->tmpref.size && !src->tmpref.buffer)
				return TEEC_ERROR_BAD_PARAMETERS;
			tmp->flags = type & (TEEC_MEM_INPUT | TEEC_MEM_OUTPUT);
			tmp->size = src->tmpref.size;
			res = TEEC_AllocateSharedMemory(ctx, tmp);
			if (res != TEEC_SUCCESS)
				return res;
			if (tmp->size && (tmp->flags & TEEC_MEM_INPUT))
				memcpy(tmp->buffer, src->tmpref.buffer, tmp->size);
			p->attr = type;
			p->u.memref.shm = tmp->priv;
			p->u.memref.size = tmp->size;
			break;
		case TEEC_MEMREF_WHOLE:
		case TEEC_MEMREF_PARTIAL_INPUT:
		case TEEC_MEMREF_PARTIAL_OUTPUT:
		case TEEC_MEMREF_PARTIAL_INOUT:
			res = teec_registered_param(ctx, type, &src->memref, p);
			if (res != TEEC_SUCCESS)
				return res;
			break;
		default:
			return TEEC_ERROR_BAD_PARAMETERS;
		}
	}
	return TEEC_SUCCESS;
}

static void teec_copy_out(struct TEEC_Operation *op, const struct teec_params *args)
{
	size_t i;

	if (!op)
		return;
	for (i = 0; i < TEEC_CONFIG_PAYLOAD_REF_COUNT; i++) {
		union TEEC_Parameter *dst = &op->params[i];
		const struct tee_param *p = &args->params[i];
		u32 type = TEEC_PARAM_TYPE_GET(op->paramTypes, i);
		struct TEEC_SharedMemory *shm;
		size_t size, offset, capacity;

		switch (type) {
		case TEEC_VALUE_OUTPUT:
		case TEEC_VALUE_INOUT:
			dst->value.a = p->u.value.a;
			dst->value.b = p->u.value.b;
			break;
		case TEEC_MEMREF_TEMP_OUTPUT:
		case TEEC_MEMREF_TEMP_INOUT:
			size = p->u.memref.size;
			if (size && size <= dst->tmpref.size)
				memcpy(dst->tmpref.buffer, args->temps[i].buffer, size);
			dst->tmpref.size = size;
			break;
		case TEEC_MEMREF_WHOLE:
		case TEEC_MEMREF_PARTIAL_OUTPUT:
		case TEEC_MEMREF_PARTIAL_INOUT:
			shm = dst->memref.parent;
			if (!(shm->flags & TEEC_MEM_OUTPUT))
				break;
			size = p->u.memref.size;
			offset = type == TEEC_MEMREF_WHOLE ? 0 : dst->memref.offset;
			capacity = type == TEEC_MEMREF_WHOLE ? shm->size : dst->memref.size;
			if (shm->shadow_buffer && size && size <= capacity)
				memcpy((char *)shm->buffer + offset,
				       (char *)shm->shadow_buffer + offset, size);
			dst->memref.size = size;
			break;
		}
	}
}

static void teec_release_temps(struct teec_params *args)
{
	size_t i;

	for (i = 0; i < TEEC_CONFIG_PAYLOAD_REF_COUNT; i++)
		TEEC_ReleaseSharedMemory(&args->temps[i]);
}

static void uuid_to_octets(uint8_t d[TEE_IOCTL_UUID_LEN],
				const struct TEEC_UUID *s)
{
	d[0] = s->timeLow >> 24;
	d[1] = s->timeLow >> 16;
	d[2] = s->timeLow >> 8;
	d[3] = s->timeLow;
	d[4] = s->timeMid >> 8;
	d[5] = s->timeMid;
	d[6] = s->timeHiAndVersion >> 8;
	d[7] = s->timeHiAndVersion;
	memcpy(d + 8, s->clockSeqAndNode, sizeof(s->clockSeqAndNode));
}

TEEC_Result TEEC_OpenSession(struct TEEC_Context *ctx,
			struct TEEC_Session *session,
			const struct TEEC_UUID *destination,
			uint32_t connection_method,
			const void *connection_data,
			struct TEEC_Operation *operation,
			uint32_t *ret_origin)
{
	struct tee_ioctl_open_session_arg arg = {
		.num_params = TEEC_CONFIG_PAYLOAD_REF_COUNT,
		.clnt_login = connection_method,
	};
	struct teec_params args = {};
	TEEC_Result res = TEEC_ERROR_BAD_PARAMETERS;
	u32 origin = TEEC_ORIGIN_API;
	int rc;

	if (!ctx || !ctx->tee || !session || !destination)
		goto out;
	uuid_to_octets(arg.uuid, destination);
	res = teec_prepare(ctx, operation, &args);
	if (res != TEEC_SUCCESS)
		goto out;
	rc = tee_client_open_session(ctx->tee, &arg, args.params);
	if (rc) {
		origin = TEEC_ORIGIN_COMMS;
		res = teec_error(rc);
		goto out;
	}
	res = arg.ret;
	origin = arg.ret_origin;
	if (res == TEEC_SUCCESS) {
		session->ctx = ctx;
		session->session_id = arg.session;
	}
	teec_copy_out(operation, &args);
out:
	teec_release_temps(&args);
	if (ret_origin)
		*ret_origin = origin;
	return res;
}
EXPORT_SYMBOL(TEEC_OpenSession);

void TEEC_CloseSession(struct TEEC_Session *session)
{
	if (!session || !session->ctx || !session->ctx->tee)
		return;
	if (tee_client_close_session(session->ctx->tee, session->session_id))
		IMSG_ERROR("Failed to close TEE session\n");
	session->ctx = NULL;
}
EXPORT_SYMBOL(TEEC_CloseSession);

TEEC_Result TEEC_InvokeCommand(struct TEEC_Session *session, uint32_t cmd_id,
		struct TEEC_Operation *operation, uint32_t *error_origin)
{
	struct tee_ioctl_invoke_arg arg = {
		.func = cmd_id,
		.num_params = TEEC_CONFIG_PAYLOAD_REF_COUNT,
	};
	struct teec_params args = {};
	TEEC_Result res = TEEC_ERROR_BAD_PARAMETERS;
	u32 origin = TEEC_ORIGIN_API;
	int rc;

	if (!session || !session->ctx || !session->ctx->tee)
		goto out;
	arg.session = session->session_id;
	res = teec_prepare(session->ctx, operation, &args);
	if (res != TEEC_SUCCESS)
		goto out;
	if (operation) {
		mutex_lock(&teec_mutex);
		operation->session = session;
		mutex_unlock(&teec_mutex);
	}
	rc = tee_client_invoke_func(session->ctx->tee, &arg, args.params);
	if (operation) {
		mutex_lock(&teec_mutex);
		operation->session = NULL;
		mutex_unlock(&teec_mutex);
	}
	if (rc) {
		origin = TEEC_ORIGIN_COMMS;
		res = teec_error(rc);
		goto out;
	}
	res = arg.ret;
	origin = arg.ret_origin;
	teec_copy_out(operation, &args);
out:
	teec_release_temps(&args);
	if (error_origin)
		*error_origin = origin;
	return res;
}
EXPORT_SYMBOL(TEEC_InvokeCommand);

void TEEC_RequestCancellation(struct TEEC_Operation *operation)
{
	struct TEEC_Session *session;
	struct tee_context *tee;

	if (!operation)
		return;
	mutex_lock(&teec_mutex);
	session = operation->session;
	if (session) {
		tee = session->ctx->tee;
		if (tee->teedev->desc->ops->cancel_req)
			tee->teedev->desc->ops->cancel_req(tee, 0, session->session_id);
	}
	mutex_unlock(&teec_mutex);
}
EXPORT_SYMBOL(TEEC_RequestCancellation);
