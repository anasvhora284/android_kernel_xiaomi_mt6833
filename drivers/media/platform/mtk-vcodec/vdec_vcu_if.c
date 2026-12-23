/*
 * Copyright (c) 2016 MediaTek Inc.
 * Author: PC Chen <pc.chen@mediatek.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#include <linux/interrupt.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <media/v4l2-mem2mem.h>
#include <uapi/linux/mtk_vcu_controls.h>
#include "mtk_vcodec_dec_pm.h"
#include "mtk_vcodec_dec.h"
#include "mtk_vcodec_drv.h"
#include "mtk_vcodec_intr.h"
#include "mtk_vcodec_util.h"
#include "vdec_ipi_msg.h"
#include "vdec_vcu_if.h"
#include "vdec_drv_if.h"
#include "smi_public.h"

static void handle_init_ack_msg(struct vdec_vcu_inst *vcu,
	struct vdec_vcu_ipi_init_ack *msg)
{
	/* mapping VCU address to kernel virtual address */
	/* the content in vsi is initialized to 0 in VCU */
	vcu->vsi = vcu_mapping_dm_addr(vcu->dev, msg->vcu_inst_addr,
		sizeof(struct vdec_vsi));
	vcu->inst_addr = msg->vcu_inst_addr;
	mtk_vcodec_debug(vcu, "vcu_inst_addr = 0x%llx", vcu->inst_addr);
}

static int handle_query_cap_ack_msg(struct vdec_vcu_inst *vcu,
	struct vdec_vcu_ipi_query_cap_ack *msg)
{
	void *data;
	size_t size;

	if (vcu->query_out == NULL || msg->id != vcu->query_id)
		return -EINVAL;

	switch (msg->id) {
	case GET_PARAM_CAPABILITY_SUPPORTED_FORMATS:
		size = sizeof(struct mtk_video_fmt) *
			MTK_MAX_DEC_CODECS_SUPPORT;
		break;
	case GET_PARAM_CAPABILITY_FRAME_SIZES:
		size = sizeof(struct mtk_codec_framesizes) *
			MTK_MAX_DEC_CODECS_SUPPORT;
		break;
	default:
		return -EINVAL;
	}

	data = vcu_mapping_dm_addr(vcu->dev, msg->vcu_data_addr, size);
	if (data == NULL)
		return -EINVAL;
	memcpy(vcu->query_out, data, size);
	return 0;
}

static struct vdec_vcu_inst *vdec_find_inst(struct mtk_vcodec_dev *dev,
	u64 ctx_id)
{
	struct vdec_vcu_inst *vcu, *found = NULL;

	mutex_lock(&dev->vcu_mutex);
	list_for_each_entry(vcu, &dev->vcu_list, list) {
		if (vcu->ctx->id == ctx_id) {
			found = vcu;
			break;
		}
	}
	mutex_unlock(&dev->vcu_mutex);
	return found;
}

static int vdec_check_codec_id(struct vdec_vcu_inst *vcu,
	struct vdec_vcu_ipi_ack *msg)
{
	int codec_id;

	switch (vcu->ctx->q_data[MTK_Q_DATA_SRC].fmt->fourcc) {
	case V4L2_PIX_FMT_H264:
		codec_id = VDEC_H264;
		break;
	case V4L2_PIX_FMT_H265:
		codec_id = VDEC_H265;
		break;
	case V4L2_PIX_FMT_HEIF:
		codec_id = VDEC_HEIF;
		break;
	case V4L2_PIX_FMT_VP8:
		codec_id = VDEC_VP8;
		break;
	case V4L2_PIX_FMT_VP9:
		codec_id = VDEC_VP9;
		break;
	case V4L2_PIX_FMT_MPEG4:
		codec_id = VDEC_MPEG4;
		break;
	case V4L2_PIX_FMT_H263:
		codec_id = VDEC_H263;
		break;
	case V4L2_PIX_FMT_MPEG1:
	case V4L2_PIX_FMT_MPEG2:
		codec_id = VDEC_MPEG12;
		break;
	case V4L2_PIX_FMT_WMV1:
	case V4L2_PIX_FMT_WMV2:
	case V4L2_PIX_FMT_WMV3:
	case V4L2_PIX_FMT_WMVA:
	case V4L2_PIX_FMT_WVC1:
		codec_id = VDEC_WMV;
		break;
	case V4L2_PIX_FMT_RV30:
		codec_id = VDEC_RV30;
		break;
	case V4L2_PIX_FMT_RV40:
		codec_id = VDEC_RV40;
		break;
	case V4L2_PIX_FMT_AV1:
		codec_id = VDEC_AV1;
		break;
	default:
		return -1;
	}

	/* the daemon passes the secure mode in status */
	return (msg->id == codec_id &&
		msg->status == vcu->ctx->dec_params.svp_mode) ? 0 : -1;
}

static void vdec_handle_get_fb(struct vdec_vcu_inst *vcu)
{
	struct vdec_vsi *vsi = (struct vdec_vsi *)vcu->vsi;
	struct vdec_fb *pfb;
	long timeout_jiff;
	int ret, i;

	if (vsi == NULL || vsi->input_driven != VDEC_INPUT_DRIVEN_CB_FRM) {
		mtk_vcodec_err(vcu, "unexpected GET_FRAME_BUFFER");
		return;
	}

	mtk_vcodec_debug(vcu, "+ try get fm form rdy q size=%d\n",
		v4l2_m2m_num_dst_bufs_ready(vcu->ctx->m2m_ctx));

	pfb = mtk_vcodec_get_fb(vcu->ctx);
	timeout_jiff = msecs_to_jiffies(1000);
	/* 1s timeout */
	while (pfb == NULL) {
		ret = wait_event_interruptible_timeout(
			vcu->ctx->fm_wq,
			 v4l2_m2m_num_dst_bufs_ready(
				 vcu->ctx->m2m_ctx) > 0 ||
			 vcu->ctx->state == MTK_STATE_FLUSH,
			 timeout_jiff);
		pfb = mtk_vcodec_get_fb(vcu->ctx);
		if (vcu->ctx->state == MTK_STATE_FLUSH)
			mtk_vcodec_debug(vcu, "get fm fail: state == FLUSH (pfb=0x%p)\n",
				pfb);
		else if (ret == 0)
			mtk_vcodec_debug(vcu, "get fm fail: timeout (pfb=0x%p)\n",
				pfb);
		else if (pfb == NULL)
			mtk_vcodec_debug(vcu, "get fm fail: unknown (ret = %d)\n",
				ret);

		if (vcu->ctx->state == MTK_STATE_FLUSH || ret != 0)
			break;
	}
	mtk_vcodec_debug(vcu, "- wait get fm pfb=0x%p\n", pfb);

	if (pfb == NULL) {
		vsi->dec.vdec_fb_va = 0;
		vsi->dec.index = 0xFF;
		mtk_vcodec_err(vcu, "Cannot get frame buffer from V4l2\n");
		return;
	}

	vsi->dec.vdec_fb_va = mtk_vcodec_buf_to_id(vcu->ctx->fb_ids,
		pfb->index, pfb);
	vsi->dec.index = pfb->index;
	for (i = 0; i < pfb->num_planes; i++)
		vsi->dec.fb_dma[i] = (u64)pfb->fb_base[i].dma_addr;
	if (pfb->dma_general_buf != 0) {
		vsi->general_buf_dma = pfb->dma_general_addr;
		vsi->general_buf_fd = pfb->general_buf_fd;
		vsi->general_buf_size = pfb->dma_general_buf->size;
	} else {
		vsi->general_buf_fd = -1;
		vsi->general_buf_size = 0;
	}
}

/*
 * A request from the daemon. It never acks a pending AP message; the result,
 * if any, goes back in msg->status.
 */
static void vdec_handle_daemon_msg(struct vdec_vcu_inst *vcu,
	struct vdec_vcu_ipi_ack *msg)
{
	struct timeval t_s, t_e;
	int ret;

	switch (msg->msg_id) {
	case VCU_IPIMSG_DEC_WAITISR:
		/* status is the hw id and indexes ctx arrays */
		if (msg->status < 0 || msg->status >= MTK_VDEC_HW_NUM) {
			msg->status = -1;
			break;
		}
		/* wait decoder done interrupt */
		do_gettimeofday(&t_s);
		ret = mtk_vcodec_wait_for_done_ctx(vcu->ctx,
			msg->status,
			MTK_INST_IRQ_RECEIVED,
			WAIT_INTR_TIMEOUT_MS);
		do_gettimeofday(&t_e);
		mtk_vcodec_perf_log("irq:%ld",
			(t_e.tv_sec - t_s.tv_sec) * 1000000 +
			(t_e.tv_usec - t_s.tv_usec));
		if (ret == -1 && msg->status == MTK_VDEC_CORE) {
			/* dump smi when vdec core timeout */
			smi_debug_bus_hang_detect(0, "VCODEC");
		}
		msg->status = ret;
		break;
	case VCU_IPIMSG_DEC_CHECK_CODEC_ID:
		msg->status = vdec_check_codec_id(vcu, msg);
		break;
	case VCU_IPIMSG_DEC_LOCK_LAT:
		vdec_decode_prepare(vcu->ctx, MTK_VDEC_LAT);
		break;
	case VCU_IPIMSG_DEC_UNLOCK_LAT:
		vdec_decode_unprepare(vcu->ctx, MTK_VDEC_LAT);
		break;
	case VCU_IPIMSG_DEC_LOCK_CORE:
	case VCU_IPIMSG_DEC_UNLOCK_CORE:
		/* payload != 0 asks for an always-on power vote */
		if (msg->payload) {
			pr_info_once("%s: always-on power not implemented\n",
				__func__);
			msg->status = -1;
		} else if (msg->msg_id == VCU_IPIMSG_DEC_LOCK_CORE) {
			vdec_decode_prepare(vcu->ctx, MTK_VDEC_CORE);
		} else {
			vdec_decode_unprepare(vcu->ctx, MTK_VDEC_CORE);
		}
		break;
	case VCU_IPIMSG_DEC_GET_FRAME_BUFFER:
		vdec_handle_get_fb(vcu);
		break;
	case VCU_IPIMSG_DEC_PUT_FRAME_BUFFER:
		mtk_vdec_put_fb(vcu->ctx, msg->msg_id);
		break;
	default:
		pr_info_once("%s: msg %X not implemented\n",
			__func__, msg->msg_id);
		msg->status = -1;
		break;
	}
}

/*
 * This function runs in interrupt context and it means there's a IPI MSG
 * from VCU.
 */
int vcu_dec_ipi_handler(void *data, unsigned int len, void *priv)
{
	struct mtk_vcodec_dev *dev = priv;
	struct vdec_vcu_ipi_ack *msg = data;
	struct vdec_vcu_inst *vcu;
	struct task_struct *task = NULL;
	struct files_struct *f = NULL;

	BUILD_BUG_ON(sizeof(struct vdec_ap_ipi_set_param) > SHARE_BUF_SIZE);
	BUILD_BUG_ON(
		sizeof(struct vdec_vcu_ipi_query_cap_ack) > SHARE_BUF_SIZE);

	vcu_get_file_lock();
	vcu_get_task(&task, &f, 0);
	vcu_put_file_lock();
	if (msg == NULL || dev == NULL || task == NULL ||
	    task->tgid != current->tgid)
		return -EINVAL;

	vcu = vdec_find_inst(dev, msg->ap_inst_addr);
	if (vcu == NULL) {
		pr_info("%s, msg %X names unknown ctx %llu\n",
			__func__, msg->msg_id, msg->ap_inst_addr);
		return -EINVAL;
	}

	if (vcu->daemon_pid != current->tgid) {
		pr_info("%s, vcu->daemon_pid:%d != current %d\n",
			__func__, vcu->daemon_pid, current->tgid);
		return 1;
	}

	mtk_vcodec_debug(vcu, "+ id=%X status = %d\n",
		msg->msg_id, msg->status);

	if (vcu->abort)
		return -EINVAL;

	if (msg->msg_id >= VCU_IPIMSG_DEC_SEND_BASE) {
		vdec_handle_daemon_msg(vcu, msg);
		return 1;
	}

	if (msg->status == 0) {
		switch (msg->msg_id) {
		case VCU_IPIMSG_DEC_INIT_ACK:
			handle_init_ack_msg(vcu, data);
			break;
		case VCU_IPIMSG_DEC_QUERY_CAP_ACK:
			if (handle_query_cap_ack_msg(vcu, data))
				msg->status = -1;
			break;
		case VCU_IPIMSG_DEC_START_ACK:
		case VCU_IPIMSG_DEC_DEINIT_ACK:
		case VCU_IPIMSG_DEC_RESET_ACK:
		case VCU_IPIMSG_DEC_SET_PARAM_ACK:
			break;
		default:
			mtk_vcodec_err(vcu, "invalid msg=%X", msg->msg_id);
			return 1;
		}
	}

	/* deinit ack timeout case handling do not touch vdec_vcu_inst
	 * or memory used after freed
	 */
	if (msg->msg_id != VCU_IPIMSG_DEC_DEINIT_ACK) {
		vcu->signaled = 1;
		vcu->failure = msg->status;
	}

	return 0;
}

static int vcodec_vcu_send_msg(struct vdec_vcu_inst *vcu, void *msg, int len)
{
	int err;
	struct task_struct *task = NULL;
	struct files_struct *f = NULL;

	mtk_vcodec_debug(vcu, "id=%X", *(uint32_t *)msg);
	if (vcu->abort)
		return -EIO;

	vcu_get_file_lock();
	vcu_get_task(&task, &f, 0);
	vcu_put_file_lock();
	if (task == NULL ||
		vcu->daemon_pid != task->tgid) {
		if (task)
			mtk_vcodec_err(vcu, "send fail pid: inst %d curr %d",
				vcu->daemon_pid, task->tgid);
		vcu->abort = 1;
		return -EIO;
	}

	vcu->failure = 0;
	vcu->signaled = 0;

	err = vcu_ipi_send(vcu->dev, vcu->id, msg, len, vcu->ctx->dev);
	if (err) {
		mtk_vcodec_err(vcu, "send fail vcu_id=%d msg_id=%X status=%d",
					   vcu->id, *(uint32_t *)msg, err);
		if (err == -EIO)
			vcu->abort = 1;
		return err;
	}
	mtk_vcodec_debug(vcu, "- ret=%d", err);
	return vcu->failure;
}

static int vcodec_send_ap_ipi(struct vdec_vcu_inst *vcu, unsigned int msg_id)
{
	struct vdec_ap_ipi_cmd msg;
	int err = 0;

	mtk_vcodec_debug(vcu, "+ id=%X", msg_id);

	memset(&msg, 0, sizeof(msg));
	msg.msg_id = msg_id;
	msg.ctx_id = vcu->ctx->id;
	msg.vcu_inst_addr = vcu->inst_addr;

	err = vcodec_vcu_send_msg(vcu, &msg, sizeof(msg));
	mtk_vcodec_debug(vcu, "- id=%X ret=%d", msg_id, err);
	return err;
}

void vcu_dec_set_pid(struct vdec_vcu_inst *vcu)
{
	struct task_struct *task = NULL;
	struct files_struct *f = NULL;

	vcu_get_file_lock();
	vcu_get_task(&task, &f, 0);
	vcu_put_file_lock();
	if (task != NULL)
		vcu->daemon_pid = task->tgid;
	else
		vcu->daemon_pid = -1;
}

int vcu_dec_set_ctx(struct vdec_vcu_inst *vcu,
	struct mtk_vcodec_mem *bs,
	struct vdec_fb *fb)
{
	int err = 0;
	struct vb2_buffer *src_vb = NULL;
	struct vb2_buffer *dst_vb = NULL;
	struct mtk_video_dec_buf *temp;

	if (bs != NULL) {
		temp = container_of(bs, struct mtk_video_dec_buf, bs_buffer);
		src_vb = &temp->vb.vb2_buf;
	}
	if (fb != NULL) {
		temp = container_of(fb, struct mtk_video_dec_buf, frame_buffer);
		dst_vb = &temp->vb.vb2_buf;
	}
	vcu_set_codec_ctx(vcu->dev,
		(void *)vcu->ctx,
		src_vb, dst_vb,
		VCU_VDEC);

	return err;
}

int vcu_dec_clear_ctx(struct vdec_vcu_inst *vcu)
{
	int err = 0;

	vcu_clear_codec_ctx(vcu->dev,
		(void *)vcu->ctx, VCU_VDEC);

	return err;
}

int vcu_dec_init(struct vdec_vcu_inst *vcu)
{
	struct vdec_ap_ipi_init msg;
	int err;

	mtk_vcodec_debug_enter(vcu);

	init_waitqueue_head(&vcu->wq);
	vcu->signaled = 0;
	vcu->failure = 0;
	vcu_get_ctx_ipi_binding_lock(vcu->dev, &vcu->ctx_ipi_binding, VCU_VDEC);

	err = vcu_ipi_register(vcu->dev, vcu->id, vcu->handler, NULL,
		vcu->ctx->dev);
	if (err != 0) {
		mtk_vcodec_err(vcu, "vcu_ipi_register fail status=%d", err);
		return err;
	}

	memset(&msg, 0, sizeof(msg));
	msg.msg_id = AP_IPIMSG_DEC_INIT;
	msg.ctx_id = vcu->ctx->id;
	msg.ap_inst_addr = vcu->ctx->id;

	mtk_vcodec_vcu_link(vcu->ctx->dev, &vcu->list);

	vcu_dec_set_pid(vcu);

	err = vcodec_vcu_send_msg(vcu, (void *)&msg, sizeof(msg));

	mtk_vcodec_debug(vcu, "- ret=%d", err);
	return err;
}

int vcu_dec_start(struct vdec_vcu_inst *vcu,
	unsigned int *data, unsigned int len,
	struct mtk_vcodec_mem *bs, struct vdec_fb *fb)
{
	struct vdec_ap_ipi_dec_start msg;
	int i;
	int err = 0;

	mtk_vcodec_debug_enter(vcu);

	memset(&msg, 0, sizeof(msg));
	msg.msg_id = AP_IPIMSG_DEC_START;
	msg.ctx_id = vcu->ctx->id;
	msg.vcu_inst_addr = vcu->inst_addr;

	for (i = 0; i < len; i++)
		msg.data[i] = data[i];

	mutex_lock(vcu->ctx_ipi_binding);
	vcu_dec_set_ctx(vcu, bs, fb);
	err = vcodec_vcu_send_msg(vcu, (void *)&msg, sizeof(msg));
	mutex_unlock(vcu->ctx_ipi_binding);

	mtk_vcodec_debug(vcu, "- ret=%d", err);
	return err;
}

int vcu_dec_deinit(struct vdec_vcu_inst *vcu)
{
	int err = 0;

	mutex_lock(vcu->ctx_ipi_binding);
	err = vcodec_send_ap_ipi(vcu, AP_IPIMSG_DEC_DEINIT);
	vcu_dec_clear_ctx(vcu);
	mutex_unlock(vcu->ctx_ipi_binding);
	mtk_vcodec_vcu_unlink(vcu->ctx->dev, &vcu->list);

	return err;
}

int vcu_dec_reset(struct vdec_vcu_inst *vcu)
{
	/* drain_type stays VDEC_FLUSH */
	return vcodec_send_ap_ipi(vcu, AP_IPIMSG_DEC_RESET);
}

int vcu_dec_query_cap(struct vdec_vcu_inst *vcu, unsigned int id, void *out)
{
	struct vdec_ap_ipi_query_cap msg;
	int err = 0;
	bool linked;

	mtk_vcodec_debug(vcu, "+ id=%X", AP_IPIMSG_DEC_QUERY_CAP);
	vcu->dev = vcu_get_plat_device(vcu->ctx->dev->plat_dev);
	if (vcu->dev  == NULL) {
		mtk_vcodec_err(vcu, "vcu device in not ready");
		return -EPROBE_DEFER;
	}

	vcu->id = (vcu->id == IPI_VCU_INIT) ? IPI_VDEC_COMMON : vcu->id;
	vcu->handler = vcu_dec_ipi_handler;

	err = vcu_ipi_register(vcu->dev, vcu->id, vcu->handler, NULL,
		vcu->ctx->dev);
	if (err != 0) {
		mtk_vcodec_err(vcu, "vcu_ipi_register fail status=%d", err);
		return err;
	}

	memset(&msg, 0, sizeof(msg));
	msg.msg_id = AP_IPIMSG_DEC_QUERY_CAP;
	msg.ctx_id = vcu->ctx->id;
	msg.ap_inst_addr = vcu->ctx->id;
	msg.id = id;

	vcu->query_id = id;
	vcu->query_out = out;
	linked = mtk_vcodec_vcu_link(vcu->ctx->dev, &vcu->list);
	vcu_dec_set_pid(vcu);
	err = vcodec_vcu_send_msg(vcu, &msg, sizeof(msg));
	vcu->query_out = NULL;
	if (linked)
		mtk_vcodec_vcu_unlink(vcu->ctx->dev, &vcu->list);
	mtk_vcodec_debug(vcu, "- id=%X ret=%d", msg.msg_id, err);
	return err;
}

int vcu_dec_set_param(struct vdec_vcu_inst *vcu, unsigned int id, void *param,
					  unsigned int size)
{
	struct vdec_ap_ipi_set_param msg;
	unsigned long *param_ptr = (unsigned long *)param;
	int err = 0;
	int i = 0;

	mtk_vcodec_debug(vcu, "+ id=%X", AP_IPIMSG_DEC_SET_PARAM);

	memset(&msg, 0, sizeof(msg));
	msg.msg_id = AP_IPIMSG_DEC_SET_PARAM;
	msg.ctx_id = vcu->ctx->id;
	msg.id = id;
	msg.vcu_inst_addr = vcu->inst_addr;
	for (i = 0; i < size; i++) {
		msg.data[i] = (__u32)(*(param_ptr + i));
		mtk_vcodec_debug(vcu, "msg.id = 0x%X, msg.data[%d]=%d",
			msg.id, i, msg.data[i]);
	}

	err = vcodec_vcu_send_msg(vcu, &msg, sizeof(msg));
	mtk_vcodec_debug(vcu, "- id=%X ret=%d", AP_IPIMSG_DEC_SET_PARAM, err);

	return err;
}

