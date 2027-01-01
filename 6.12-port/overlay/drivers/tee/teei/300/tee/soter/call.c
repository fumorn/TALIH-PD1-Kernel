// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2015-2019, MICROTRUST Incorporated
 * All Rights Reserved.
 *
 */

#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/slab.h>
#include <linux/sched.h>
#include <tee_drv.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/delay.h>
#include <linux/atomic.h>

#define IMSG_TAG "[tz_driver]"
#include <imsg_log.h>

#include "soter_private.h"
#include "soter_smc.h"
#include <teei_cancel_cmd.h>

#ifdef CONFIG_MICROTRUST_TZDRIVER_DYNAMICAL_DEBUG
unsigned long ree_dynamical_debug;
struct timeval start_val;
struct timeval end_val;
#endif

static struct tee_shm *get_msg_arg(struct tee_context *ctx, size_t num_params,
				   struct optee_msg_arg **msg_arg,
				   phys_addr_t *msg_parg)
{
	int rc;
	struct tee_shm *shm;
	struct optee_msg_arg *ma;

	shm = isee_shm_alloc(ctx, OPTEE_MSG_GET_ARG_SIZE(num_params),
			    TEE_SHM_MAPPED);
	if (IS_ERR(shm))
		return shm;

	ma = isee_shm_get_va(shm, 0);
	if (IS_ERR(ma)) {
		rc = PTR_ERR(ma);
		goto out;
	}

	rc = isee_shm_get_pa(shm, 0, msg_parg);
	if (rc)
		goto out;

	memset(ma, 0, OPTEE_MSG_GET_ARG_SIZE(num_params));
	ma->num_params = num_params;
	*msg_arg = ma;
out:
	if (rc) {
		isee_shm_free(shm);
		return ERR_PTR(rc);
	}

	return shm;
}

/* Requires the filpstate mutex to be held */
static struct soter_session *find_session(struct soter_context_data *ctxdata,
					  u32 session_id)
{
	struct soter_session *sess;

	list_for_each_entry(sess, &ctxdata->sess_list, list_node)
		if (sess->session_id == session_id)
			return sess;

	return NULL;
}

/**
 * isee_from_msg_param() - convert from OPTEE_MSG parameters to
 *			    struct tee_param
 * @params:	subsystem internal parameter representation
 * @num_params:	number of elements in the parameter arrays
 * @msg_params:	OPTEE_MSG parameters
 * Returns 0 on success or <0 on failure
 */
int isee_from_msg_param(struct tee_param *params, size_t num_params,
			 const struct optee_msg_param *msg_params)
{
	int rc;
	size_t n;
	struct tee_shm *shm;
	phys_addr_t pa;

	for (n = 0; n < num_params; n++) {
		struct tee_param *p = params + n;
		const struct optee_msg_param *mp = msg_params + n;
		u32 attr = mp->attr & OPTEE_MSG_ATTR_TYPE_MASK;

		switch (attr) {
		case OPTEE_MSG_ATTR_TYPE_NONE:
			p->attr = TEE_IOCTL_PARAM_ATTR_TYPE_NONE;
			memset(&p->u, 0, sizeof(p->u));
			break;
		case OPTEE_MSG_ATTR_TYPE_VALUE_INPUT:
		case OPTEE_MSG_ATTR_TYPE_VALUE_OUTPUT:
		case OPTEE_MSG_ATTR_TYPE_VALUE_INOUT:
			p->attr = TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_INPUT +
				  attr - OPTEE_MSG_ATTR_TYPE_VALUE_INPUT;
			p->u.value.a = mp->u.value.a;
			p->u.value.b = mp->u.value.b;
			p->u.value.c = mp->u.value.c;
			break;
		case OPTEE_MSG_ATTR_TYPE_TMEM_INPUT:
		case OPTEE_MSG_ATTR_TYPE_TMEM_OUTPUT:
		case OPTEE_MSG_ATTR_TYPE_TMEM_INOUT:
			p->attr = TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT +
				  attr - OPTEE_MSG_ATTR_TYPE_TMEM_INPUT;
			p->u.memref.size = mp->u.tmem.size;
			shm = (struct tee_shm *)(unsigned long)
				mp->u.tmem.shm_ref;
			if (!shm) {
				p->u.memref.shm_offs = 0;
				p->u.memref.shm = NULL;
				break;
			}
			rc = isee_shm_get_pa(shm, 0, &pa);
			if (rc)
				return rc;
			p->u.memref.shm_offs = mp->u.tmem.buf_ptr - pa;
			p->u.memref.shm = shm;

			/* Check that the memref is covered by the shm object */
			if (p->u.memref.size) {
				size_t o = p->u.memref.shm_offs +
					   p->u.memref.size - 1;

				rc = isee_shm_get_pa(shm, o, NULL);
				if (rc)
					return rc;
			}
			break;
		default:
			return -EINVAL;
		}
	}
	return 0;
}

/**
 * isee_to_msg_param() - convert from struct tee_params to OPTEE_MSG parameters
 * @msg_params:	OPTEE_MSG parameters
 * @num_params:	number of elements in the parameter arrays
 * @params:	subsystem itnernal parameter representation
 * Returns 0 on success or <0 on failure
 */
int isee_to_msg_param(struct optee_msg_param *msg_params, size_t num_params,
		       const struct tee_param *params)
{
	int rc;
	size_t n;
	phys_addr_t pa;

	for (n = 0; n < num_params; n++) {
		const struct tee_param *p = params + n;
		struct optee_msg_param *mp = msg_params + n;

		switch (p->attr) {
		case TEE_IOCTL_PARAM_ATTR_TYPE_NONE:
			mp->attr = TEE_IOCTL_PARAM_ATTR_TYPE_NONE;
			memset(&mp->u, 0, sizeof(mp->u));
			break;
		case TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_INPUT:
		case TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_OUTPUT:
		case TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_INOUT:
			mp->attr = OPTEE_MSG_ATTR_TYPE_VALUE_INPUT + p->attr -
				   TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_INPUT;
			mp->u.value.a = p->u.value.a;
			mp->u.value.b = p->u.value.b;
			mp->u.value.c = p->u.value.c;
			break;
		case TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT:
		case TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_OUTPUT:
		case TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INOUT:
			mp->attr = OPTEE_MSG_ATTR_TYPE_TMEM_INPUT +
				   p->attr -
				   TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT;
			mp->u.tmem.shm_ref = (unsigned long)p->u.memref.shm;
			mp->u.tmem.size = p->u.memref.size;
			if (!p->u.memref.shm) {
				mp->u.tmem.buf_ptr = 0;
				break;
			}
			rc = isee_shm_get_pa_range(p->u.memref.shm,
						   p->u.memref.shm_offs,
						   p->u.memref.size, &pa);
			if (rc)
				return rc;
			mp->u.tmem.buf_ptr = pa;
			mp->attr |= OPTEE_MSG_ATTR_CACHE_PREDEFINED <<
					OPTEE_MSG_ATTR_CACHE_SHIFT;
			break;
		default:
			return -EINVAL;
		}
	}
	return 0;
}

#ifdef CONFIG_MICROTRUST_TZDRIVER_DYNAMICAL_DEBUG
static int unhexify(char *obuf, __u8 *ibuf, int len)
{
	char *p = NULL;
	int i = 0;

	p = obuf;

	for (i = 0; i < len; i++)
		p += sprintf(p, "%02x", ibuf[i]);

	return 0;
}
#endif

static void soter_load_note(struct tee_context *ctx, const char *source, int err)
{
	/* Sessions may share this context; record only the loader task's first local failure. */
	if (READ_ONCE(ctx->load_owner) == current && !ctx->load_err) {
		ctx->load_source = source;
		ctx->load_err = err;
	}
}

int soter_open_session(struct tee_context *ctx,
		       struct tee_ioctl_open_session_arg *arg,
		       struct tee_param *param)
{
	struct soter_context_data *ctxdata = ctx->data;
	int rc, transport, unpack;
	struct tee_shm *shm;
	struct optee_msg_arg *msg_arg;
	phys_addr_t msg_parg;
	struct soter_session *sess = NULL;

	while (teei_capi_ready != 1)
		msleep(50);

	/* +2 for the meta parameters added below */
	shm = get_msg_arg(ctx, arg->num_params + 2, &msg_arg, &msg_parg);
	if (IS_ERR(shm)) {
		soter_load_note(ctx, "shm", PTR_ERR(shm));
		return PTR_ERR(shm);
	}

	msg_arg->cmd = OPTEE_MSG_CMD_OPEN_SESSION;
	msg_arg->cancel_id = arg->cancel_id;

	/*
	 * Initialize and add the meta parameters needed when opening a
	 * session.
	 */
	msg_arg->params[0].attr = OPTEE_MSG_ATTR_TYPE_VALUE_INPUT |
				  OPTEE_MSG_ATTR_META;
	msg_arg->params[1].attr = OPTEE_MSG_ATTR_TYPE_VALUE_INPUT |
				  OPTEE_MSG_ATTR_META;
	memcpy(&msg_arg->params[0].u.value, arg->uuid, sizeof(arg->uuid));
	memcpy(&msg_arg->params[1].u.value, arg->uuid, sizeof(arg->clnt_uuid));
	msg_arg->params[1].u.value.c = arg->clnt_login;

	rc = isee_to_msg_param(msg_arg->params + 2, arg->num_params, param);
	if (rc) {
		soter_load_note(ctx, "pack", rc);
		goto out;
	}

	sess = kzalloc(sizeof(*sess), GFP_KERNEL);
	if (!sess) {
		rc = -ENOMEM;
		soter_load_note(ctx, "session", rc);
		goto out;
	}

	if (!READ_ONCE(ctx->load_owner))
		IMSG_PRINTK("T105 fw-open-send comm=%.15s pid=%d\n",
			    current->comm, current->pid);
	transport = soter_do_call_with_arg(ctx, msg_parg);
	if (!READ_ONCE(ctx->load_owner))
		IMSG_PRINTK("T105 fw-open-reply comm=%.15s rc=%d ret=0x%x origin=%u\n",
			    current->comm, transport, msg_arg->ret,
			    msg_arg->ret_origin);
	if (transport) {
		soter_load_note(ctx, "forward", transport);
		msg_arg->ret = TEEC_ERROR_COMMUNICATION;
		msg_arg->ret_origin = TEEC_ORIGIN_COMMS;
	}

	if (msg_arg->ret == TEEC_SUCCESS) {
		/* A new session has been created, add it to the list. */
		sess->session_id = msg_arg->session;
#ifdef CONFIG_MICROTRUST_TZDRIVER_DYNAMICAL_DEBUG
		memset(sess->uuid, 0, TEEI_UUID_MAX_LEN);
		unhexify(sess->uuid, arg->uuid, sizeof(arg->uuid));
#endif
		mutex_lock(&ctxdata->mutex);
		list_add(&sess->list_node, &ctxdata->sess_list);
		mutex_unlock(&ctxdata->mutex);
	} else {
		kfree(sess);
	}

	unpack = isee_from_msg_param(param, arg->num_params, msg_arg->params + 2);
	soter_load_note(ctx, unpack ? "unpack" : "reply", unpack);
	if (unpack) {
		arg->ret = TEEC_ERROR_COMMUNICATION;
		arg->ret_origin = TEEC_ORIGIN_COMMS;
		/* Close session again to avoid leakage */
		soter_close_session(ctx, msg_arg->session);
	} else {
		arg->session = msg_arg->session;
		arg->ret = msg_arg->ret;
		arg->ret_origin = msg_arg->ret_origin;
	}
out:
	isee_shm_free(shm);

	return rc;
}

int soter_close_session(struct tee_context *ctx, u32 session)
{
	struct soter_context_data *ctxdata = ctx->data;
	struct tee_shm *shm;
	struct optee_msg_arg *msg_arg;
	phys_addr_t msg_parg;
	struct soter_session *sess;

	/* Check that the session is valid and remove it from the list */
	mutex_lock(&ctxdata->mutex);
	sess = find_session(ctxdata, session);
	if (sess)
		list_del(&sess->list_node);
	mutex_unlock(&ctxdata->mutex);
	if (!sess)
		return -EINVAL;

	kfree(sess);

	shm = get_msg_arg(ctx, 0, &msg_arg, &msg_parg);
	if (IS_ERR(shm))
		return PTR_ERR(shm);

	msg_arg->cmd = OPTEE_MSG_CMD_CLOSE_SESSION;
	msg_arg->session = session;
	soter_do_call_with_arg(ctx, msg_parg);

	isee_shm_free(shm);

	return 0;
}


/*
 * T116: observe only the fixed four-byte KeymasterResponse error_code.
 * Installed libkeymaster_messages.so KeymasterResponse::Deserialize reads
 * this LE u32 first and returns immediately if nonzero. No other reply byte
 * is read. The mapping identity, type, original capacity and returned size
 * are validated before this read; the firmware's physical descriptor is
 * never dereferenced.
 */
#define T116_HAL_REPLY_CAPACITY 0x11800UL
#define T116_KERNEL_SHM_CAPACITY 0x12000UL

struct t116_reply_snapshot {
	struct tee_shm *shm;
	size_t shm_offs;
	size_t logical_size;
	size_t kernel_size;
	bool captured;
};

static atomic_t t116_reply_status_budget = ATOMIC_INIT(6);

static bool t116_reply_status_command(u32 func)
{
	return func == 0x48 || func == 0x4c || func == 0x50 ||
	       func == 0x04 || func == 0x08 || func == 0x0c;
}

static void t116_capture_reply_snapshot(const struct tee_context *ctx,
					u32 func, u32 num_params,
					const struct tee_param *param,
					struct t116_reply_snapshot *snap)
{
	struct tee_shm *shm;
	u64 t2;

	memset(snap, 0, sizeof(*snap));
	if (READ_ONCE(ctx->load_owner) || !t116_reply_status_command(func) ||
	    num_params < 3)
		return;
	t2 = param[2].attr & TEE_IOCTL_PARAM_ATTR_TYPE_MASK;
	if (t2 != TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_OUTPUT &&
	    t2 != TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INOUT)
		return;
	shm = param[2].u.memref.shm;
	if (!shm)
		return;
	snap->shm = shm;
	snap->shm_offs = param[2].u.memref.shm_offs;
	snap->logical_size = param[2].u.memref.size;
	snap->kernel_size = isee_shm_get_size(shm);
	snap->captured = true;
}

static void t116_log_reply_status(const struct tee_context *ctx, u32 func,
				  int transport, int unpack, u32 num_params,
				  const struct tee_param *param,
				  const struct t116_reply_snapshot *snap)
{
	u64 a0, a1, a2, t0, t1, t2, p2_raw = 0;
	u32 p0_code = 0, p2_size = 0, p2_hi = 0, avail = 0;
	u32 error_code = 0;
	const char *reason = NULL;
	void *va;

	if (READ_ONCE(ctx->load_owner) || transport != 0 ||
	    !t116_reply_status_command(func))
		return;
	if (atomic_dec_if_positive(&t116_reply_status_budget) < 0)
		return;
	if (unpack != 0 || num_params < 3) {
		IMSG_PRINTK("T116 reply-status func=0x%x pid=%d comm=%.15s state=not-read reason=unpack transport=%d unpack=%d nparams=%u\n",
			    func, current->pid, current->comm, transport, unpack,
			    num_params);
		return;
	}

	a0 = param[0].attr;
	a1 = param[1].attr;
	a2 = param[2].attr;
	t0 = a0 & TEE_IOCTL_PARAM_ATTR_TYPE_MASK;
	t1 = a1 & TEE_IOCTL_PARAM_ATTR_TYPE_MASK;
	t2 = a2 & TEE_IOCTL_PARAM_ATTR_TYPE_MASK;
	/* Internal TEE_IOCTL types after conversion; only output-capable slots. */
	if (t0 == TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_OUTPUT ||
	    t0 == TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_INOUT) {
		p0_code = (u32)param[0].u.value.a;
		avail |= 1;
	}
	if (t2 == TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_OUTPUT ||
	    t2 == TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INOUT) {
		p2_raw = param[2].u.memref.size;
		avail |= 4;
	}
	p2_size = (u32)p2_raw;
	p2_hi = (u32)(p2_raw >> 32);

	if (func == 0x4c) {
		/* The no-request wrapper has only p2; p0 is not a status slot. */
		if (t0 != TEE_IOCTL_PARAM_ATTR_TYPE_NONE)
			reason = "p0-not-none";
		else if (!(avail & 4))
			reason = "p2-not-output";
	} else if (!(avail & 1)) {
		reason = "p0-not-output";
	} else if (p0_code != 0) {
		reason = "p0-nonzero";
	} else if (!(avail & 4)) {
		reason = "p2-not-output";
	}

	if (!reason && !snap->captured)
		reason = "no-original-snapshot";
	if (!reason && (!snap->shm || snap->shm_offs != 0))
		reason = "original-region";
	if (!reason && snap->logical_size != T116_HAL_REPLY_CAPACITY)
		reason = "original-capacity";
	if (!reason && snap->kernel_size != T116_KERNEL_SHM_CAPACITY)
		reason = "kernel-capacity";
	if (!reason && (param[2].u.memref.shm != snap->shm ||
			param[2].u.memref.shm_offs != snap->shm_offs))
		reason = "mapping-mismatch";
	if (!reason && p2_hi != 0)
		reason = "returned-size-high";
	if (!reason && (p2_size < 4 || p2_size > snap->logical_size ||
			p2_size > snap->kernel_size))
		reason = "returned-size";
	if (!reason) {
		va = isee_shm_get_va(snap->shm, snap->shm_offs);
		if (IS_ERR_OR_NULL(va)) {
			reason = "mapping-va";
		} else {
			/* The only reply bytes read: fixed LE u32 at offset zero. */
			memcpy(&error_code, va, sizeof(error_code));
		}
	}

	if (reason) {
		IMSG_PRINTK("T116 reply-status func=0x%x pid=%d comm=%.15s state=not-read reason=%s attrs=0x%llx,0x%llx,0x%llx avail=0x%x p0_a=0x%x p2_size=0x%x p2_hi_nonzero=%u orig_off=0x%zx orig_size=0x%zx kernel_size=0x%zx\n",
			    func, current->pid, current->comm, reason, t0, t1, t2,
			    avail, p0_code, p2_size, p2_hi != 0, snap->shm_offs,
			    snap->logical_size, snap->kernel_size);
		return;
	}

	IMSG_PRINTK("T116 reply-status func=0x%x pid=%d comm=%.15s state=read error_code=0x%08x error_code_s32=%d p2_size=0x%x orig_size=0x%zx kernel_size=0x%zx\n",
		    func, current->pid, current->comm, error_code,
		    (int)(s32)error_code, p2_size, snap->logical_size,
		    snap->kernel_size);
}

int soter_invoke_func(struct tee_context *ctx, struct tee_ioctl_invoke_arg *arg,
		      struct tee_param *param)
{
	struct soter_context_data *ctxdata = ctx->data;
	struct tee_shm *shm;
	struct optee_msg_arg *msg_arg;
	phys_addr_t msg_parg;
	struct soter_session *sess;
	int rc, transport, unpack;
#ifdef CONFIG_MICROTRUST_TZDRIVER_DYNAMICAL_DEBUG
	long time_used;
#endif

	/* Check that the session is valid */
	mutex_lock(&ctxdata->mutex);
	sess = find_session(ctxdata, arg->session);
	mutex_unlock(&ctxdata->mutex);
	if (!sess) {
		soter_load_note(ctx, "session", -EINVAL);
		return -EINVAL;
	}

	shm = get_msg_arg(ctx, arg->num_params, &msg_arg, &msg_parg);
	if (IS_ERR(shm)) {
		soter_load_note(ctx, "shm", PTR_ERR(shm));
		return PTR_ERR(shm);
	}
	msg_arg->cmd = OPTEE_MSG_CMD_INVOKE_COMMAND;
	msg_arg->func = arg->func;
	msg_arg->session = arg->session;
	msg_arg->cancel_id = arg->cancel_id;

	rc = isee_to_msg_param(msg_arg->params, arg->num_params, param);
	if (rc) {
		soter_load_note(ctx, "pack", rc);
		goto out;
	}

#ifdef CONFIG_MICROTRUST_TZDRIVER_DYNAMICAL_DEBUG
	if (tzdriver_dynamical_debug_flag == 1) {
		IMSG_PRINTK("TEEI: %s START (TA: %s).\n",
							__func__, sess->uuid);
		do_gettimeofday(&start_val);
		if (likely(ree_dynamical_debug == REE_DYNAMICAL_START)) {
			time_used = (start_val.tv_sec - end_val.tv_sec)
				* 1000000 +
				(start_val.tv_usec - end_val.tv_usec);
			IMSG_PRINTK(
				"TEEI: TA(%s) CMD_ID: 0x%x REE USED %ld us.\n",
				sess->uuid, arg->func, time_used);
		}
	}
#endif

	if (!READ_ONCE(ctx->load_owner))
		IMSG_PRINTK("T105 fw-invoke-send comm=%.15s pid=%d func=0x%x\n",
			    current->comm, current->pid, arg->func);
	struct t116_reply_snapshot t116_snap;

	t116_capture_reply_snapshot(ctx, arg->func, arg->num_params, param,
				    &t116_snap);
	transport = soter_do_call_with_arg(ctx, msg_parg);
	if (!READ_ONCE(ctx->load_owner))
		IMSG_PRINTK("T105 fw-invoke-reply comm=%.15s rc=%d ret=0x%x origin=%u\n",
			    current->comm, transport, msg_arg->ret,
			    msg_arg->ret_origin);
	if (transport) {
		soter_load_note(ctx, "forward", transport);
		msg_arg->ret = TEEC_ERROR_COMMUNICATION;
		msg_arg->ret_origin = TEEC_ORIGIN_COMMS;
	}

#ifdef CONFIG_MICROTRUST_TZDRIVER_DYNAMICAL_DEBUG
	if (tzdriver_dynamical_debug_flag == 1) {
		do_gettimeofday(&end_val);
		time_used = (end_val.tv_sec - start_val.tv_sec) * 1000000
				+ (end_val.tv_usec - start_val.tv_usec);

		IMSG_PRINTK("TEEI: TA(%s) CMD_ID: 0x%x TEE USED %ld us.\n",
				sess->uuid, arg->func, time_used);
		if (unlikely(ree_dynamical_debug != REE_DYNAMICAL_START))
			ree_dynamical_debug = REE_DYNAMICAL_START;
	}
#endif

	unpack = isee_from_msg_param(param, arg->num_params, msg_arg->params);
	soter_load_note(ctx, unpack ? "unpack" : "reply", unpack);
	t116_log_reply_status(ctx, arg->func, transport, unpack, arg->num_params,
			      param, &t116_snap);
	if (unpack) {
		msg_arg->ret = TEEC_ERROR_COMMUNICATION;
		msg_arg->ret_origin = TEEC_ORIGIN_COMMS;
	}

	arg->ret = msg_arg->ret;
	arg->ret_origin = msg_arg->ret_origin;
out:
	isee_shm_free(shm);
	return rc;
}

struct soter_cancel_struct {
	u32 session_id;
	u32 cancel_id;
};

int soter_cancel_func(struct tee_context *ctx, u32 cancel_id, u32 session)
{
	struct soter_context_data *ctxdata = ctx->data;
	struct soter_cancel_struct cancel_param;
	struct soter_session *sess = NULL;

	if ((void *)cancel_message_buff == NULL) {
		IMSG_ERROR("[%s][%d]cancel_message_buff is NULL!\n",
				__func__, __LINE__);
		return -EINVAL;
	}

	mutex_lock(&ctxdata->mutex);
	sess = find_session(ctxdata, session);
	mutex_unlock(&ctxdata->mutex);
	if (sess == NULL) {
		IMSG_ERROR("[%s][%d]session is NULL!\n",
				__func__, __LINE__);
		return -EINVAL;
	}

	cancel_param.session_id = session;
	cancel_param.cancel_id = cancel_id;
	memcpy((void *)cancel_message_buff,
			   (void *)&cancel_param,
			   sizeof(struct soter_cancel_struct));

	return send_cancel_command(0);
}
