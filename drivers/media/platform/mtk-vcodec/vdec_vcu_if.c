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

#include <linux/delay.h>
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
	if (vcu == NULL)
		return;
	mtk_vcodec_debug(vcu, "+ ctx_id = %d ap_inst_addr = 0x%llx",
		msg->ctx_id, (unsigned long long)msg->ap_inst_addr);

	/* mapping VCU address to kernel virtual address */
	/* the content in vsi is initialized to 0 in VCU */
	vcu->vsi = vcu_mapping_dm_addr(vcu->dev,
		(uintptr_t)msg->vcu_inst_addr);
	vcu->inst_addr = msg->vcu_inst_addr;
	mtk_vcodec_debug(vcu, "- vcu_inst_addr = 0x%llx",
		(unsigned long long)vcu->inst_addr);
}

static void handle_query_cap_ack_msg(struct vdec_vcu_inst *vcu,
	struct vdec_vcu_ipi_query_cap_ack *msg)
{
	void *data;
	size_t size = 0;

	if (vcu == NULL || vcu->query_out == NULL)
		return;
	if (vcu->query_id != msg->id) {
		mtk_vcodec_err(vcu, "query cap id mismatch: expected %u got %u",
			vcu->query_id, msg->id);
		return;
	}
	mtk_vcodec_debug(vcu, "+ ap_inst_addr = 0x%llx, vcu_data_addr = 0x%llx, id = %d",
		(unsigned long long)msg->ap_inst_addr,
		(unsigned long long)msg->vcu_data_addr, msg->id);

	/* mapping VCU address to kernel virtual address */
	data = vcu_mapping_dm_addr(vcu->dev, (uintptr_t)msg->vcu_data_addr);
	if (data == NULL)
		return;

	switch (msg->id) {
	case GET_PARAM_VDEC_CAP_SUPPORTED_FORMATS:
		size = sizeof(struct mtk_video_fmt);
		memcpy(vcu->query_out, data,
			size * MTK_MAX_DEC_CODECS_SUPPORT);
		mtk_vcodec_fix_fourcc(vcu->query_out, size,
			MTK_MAX_DEC_CODECS_SUPPORT);
		break;
	case GET_PARAM_VDEC_CAP_FRAME_SIZES:
		size = sizeof(struct mtk_codec_framesizes);
		memcpy(vcu->query_out, data,
			size * MTK_MAX_DEC_CODECS_SUPPORT);
		mtk_vcodec_fix_fourcc(vcu->query_out, size,
			MTK_MAX_DEC_CODECS_SUPPORT);
		break;
	case GET_PARAM_VDEC_CAP_MAX_BUF_INFO:
		size = sizeof(struct vdec_max_buf_info);
		memcpy(vcu->query_out, data, size);
		break;
	case GET_PARAM_VDEC_CAP_FRAMEINTERVALS:
		size = sizeof(struct mtk_video_frame_frameintervals);
		memcpy(vcu->query_out, data, size);
		break;
	default:
		break;
	}
	mtk_vcodec_debug(vcu, "- vcu_inst_addr = 0x%llx",
		(unsigned long long)vcu->inst_addr);
}

static int check_codec_id(struct vdec_vcu_ipi_ack *msg,
	unsigned int fmt, unsigned int svp)
{
	int codec_id = 0;

	switch (fmt) {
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
		pr_info("%s no fourcc 0x%x\n", __func__, fmt);
		break;
	}

	if (codec_id == 0) {
		pr_info("[error] vdec unsupported fourcc\n");
		return -1;
	}
	if (msg->id == codec_id && msg->status == (int)svp) {
		mtk_v4l2_debug(2, "%s ipi id %d svp %d is correct\n",
			__func__, msg->id, msg->status);
		return 0;
	}
	mtk_v4l2_debug(2, "[Info] ipi id %d svp %d is incorrect\n",
		msg->id, msg->status);
	return -1;
}

static struct vdec_vcu_inst *vdec_find_vcu_by_ctx_id(
	struct mtk_vcodec_dev *dev, int msg_ctx_id)
{
	struct vdec_vcu_inst *tmp_vcu;
	struct vdec_vcu_inst *found = NULL;

	mutex_lock(&dev->vcu_mutex);
	list_for_each_entry(tmp_vcu, &dev->vcu_list, list) {
		if (tmp_vcu->ctx != NULL && tmp_vcu->ctx->id == msg_ctx_id) {
			found = tmp_vcu;
			break;
		}
	}
	mutex_unlock(&dev->vcu_mutex);

	return found;
}

/*
 * This function runs in interrupt context and it means there's a IPI MSG
 * from VCU.
 */
int vcu_dec_ipi_handler(void *data, unsigned int len, void *priv)
{
	struct vdec_vcu_ipi_ack *msg = data;
	struct mtk_vcodec_dev *dev = (struct mtk_vcodec_dev *)priv;
	struct vdec_vcu_inst *vcu = NULL;
	struct vdec_fb *pfb;
	struct timeval t_s, t_e;
	struct task_struct *task = NULL;
	struct files_struct *f = NULL;
	struct vdec_vsi *vsi;
	long timeout_jiff;
	int msg_ctx_id;
	int ret = 0;
	int i = 0;

	BUILD_BUG_ON(sizeof(struct vdec_ap_ipi_cmd) > SHARE_BUF_SIZE);
	BUILD_BUG_ON(sizeof(struct vdec_ap_ipi_init) > SHARE_BUF_SIZE);
	BUILD_BUG_ON(sizeof(struct vdec_ap_ipi_dec_start) > SHARE_BUF_SIZE);
	BUILD_BUG_ON(sizeof(struct vdec_ap_ipi_set_param) > SHARE_BUF_SIZE);
	BUILD_BUG_ON(sizeof(struct vdec_ap_ipi_query_cap) > SHARE_BUF_SIZE);
	BUILD_BUG_ON(sizeof(struct vdec_vcu_ipi_ack) > SHARE_BUF_SIZE);
	BUILD_BUG_ON(sizeof(struct vdec_vcu_ipi_init_ack) > SHARE_BUF_SIZE);
	BUILD_BUG_ON(sizeof(struct vdec_vcu_ipi_query_cap_ack) > SHARE_BUF_SIZE);
	BUILD_BUG_ON(sizeof(struct vdec_vcu_ipi_mem_op) > SHARE_BUF_SIZE);

	vcu_get_file_lock();
	vcu_get_task(&task, &f, 0);
	vcu_put_file_lock();
	if (msg == NULL || dev == NULL || task == NULL ||
	    task->tgid != current->tgid ||
	    msg->ap_inst_addr == 0)
		return -EINVAL;

	msg_ctx_id = (int)msg->ap_inst_addr;
	vcu = vdec_find_vcu_by_ctx_id(dev, msg_ctx_id);
	if (vcu == NULL) {
		mtk_v4l2_err("msg vcu not exist %d\n", msg_ctx_id);
		return -EINVAL;
	}

	if (vcu->daemon_pid != current->tgid) {
		pr_info("%s, vcu->daemon_pid:%d != current %d\n",
			__func__, vcu->daemon_pid, current->tgid);
		return 1;
	}

	vsi = (struct vdec_vsi *)vcu->vsi;
	mtk_vcodec_debug(vcu, "+ id=%X status = %d vcu:%p\n",
		msg->msg_id, msg->status, vcu);

	if (vcu->abort)
		return -EINVAL;

	if (msg->msg_id == VCU_IPIMSG_DEC_CHECK_CODEC_ID) {
		if (vcu->ctx->q_data[MTK_Q_DATA_SRC].fmt != NULL &&
		    check_codec_id(msg,
			vcu->ctx->q_data[MTK_Q_DATA_SRC].fmt->fourcc,
			vcu->ctx->dec_params.svp_mode) == 0)
			msg->status = 0;
		else
			msg->status = -1;
		ret = 1;
	} else if (msg->msg_id == VCU_IPIMSG_DEC_WAITISR) {
		if ((unsigned int)msg->status >= MTK_VDEC_HW_NUM) {
			mtk_vcodec_err(vcu, "invalid vdec hw_id %d",
				msg->status);
			msg->status = -EINVAL;
			return 1;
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
		ret = 1;
	} else if (msg->status == 0) {
		switch (msg->msg_id) {
		case VCU_IPIMSG_DEC_INIT_DONE:
			handle_init_ack_msg(vcu, data);
			break;
		case VCU_IPIMSG_DEC_QUERY_CAP_DONE:
			handle_query_cap_ack_msg(vcu, data);
			break;
		case VCU_IPIMSG_DEC_START_DONE:
		case VCU_IPIMSG_DEC_DEINIT_DONE:
		case VCU_IPIMSG_DEC_RESET_DONE:
		case VCU_IPIMSG_DEC_SET_PARAM_DONE:
			break;
		case VCU_IPIMSG_DEC_LOCK_LAT:
			vdec_decode_prepare(vcu->ctx, MTK_VDEC_LAT);
			ret = 1;
			break;
		case VCU_IPIMSG_DEC_UNLOCK_LAT:
			vdec_decode_unprepare(vcu->ctx, MTK_VDEC_LAT);
			ret = 1;
			break;
		case VCU_IPIMSG_DEC_LOCK_CORE:
			if (msg->payload) {
				mtk_vcodec_dec_pw_on(&dev->pm, MTK_VDEC_CORE);
				mutex_lock(&dev->vcu_mutex);
				dev->dec_ao_pw_cnt++;
				mutex_unlock(&dev->vcu_mutex);
			} else {
				vdec_decode_prepare(vcu->ctx, MTK_VDEC_CORE);
			}
			ret = 1;
			break;
		case VCU_IPIMSG_DEC_UNLOCK_CORE:
			if (msg->payload) {
				bool do_off = false;

				mutex_lock(&dev->vcu_mutex);
				if (dev->dec_ao_pw_cnt > 0) {
					dev->dec_ao_pw_cnt--;
					do_off = true;
				}
				mutex_unlock(&dev->vcu_mutex);
				if (do_off)
					mtk_vcodec_dec_pw_off(&dev->pm,
						MTK_VDEC_CORE);
			} else {
				vdec_decode_unprepare(vcu->ctx, MTK_VDEC_CORE);
			}
			ret = 1;
			break;
		case VCU_IPIMSG_DEC_GET_FRAME_BUFFER:
			if (vsi == NULL) {
				mtk_vcodec_err(vcu, "vsi is NULL");
				return -EINVAL;
			}
			if (vsi->input_driven != INPUT_DRIVEN_CB_FRM) {
				mtk_vcodec_err(vcu,
					"Cannot use IPIMSG_DEC_GET_FRAME_BUFFER %d\n",
					vsi->input_driven);
				break;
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
					mtk_vcodec_debug(vcu,
						"get fm fail: state == FLUSH (pfb=0x%p)\n",
						pfb);
				else if (ret == 0)
					mtk_vcodec_debug(vcu,
						"get fm fail: timeout (pfb=0x%p)\n",
						pfb);
				else if (pfb == NULL)
					mtk_vcodec_debug(vcu,
						"get fm fail: unknown (ret = %d)\n",
						ret);

				if (vcu->ctx->state == MTK_STATE_FLUSH ||
				    ret != 0)
					break;
			}
			mtk_vcodec_debug(vcu, "- wait get fm pfb=0x%p\n", pfb);

			vsi->dec.vdec_fb_va = 0;
			if (pfb != NULL) {
				vsi->dec.vdec_fb_va = mtk_vcodec_buf_to_id(
					vcu->ctx->fb_ids, pfb->index, pfb);
				vsi->dec.index = pfb->index;
				for (i = 0; i < (int)pfb->num_planes &&
				     i < VIDEO_MAX_PLANES; i++) {
					vsi->dec.fb_dma[i] = (u64)
						pfb->fb_base[i].dma_addr;
					mtk_vcodec_debug(vcu,
						"+ vsi->dec.fb_dma[%d]:%llx\n",
						i,
						(unsigned long long)vsi->dec.fb_dma[i]);
				}
				if (pfb->dma_general_buf != NULL) {
					vsi->general_buf_dma =
						pfb->dma_general_addr;
					vsi->general_buf_fd =
						pfb->general_buf_fd;
					vsi->general_buf_size =
						pfb->dma_general_buf->size;
					mtk_vcodec_debug(vcu,
						"fb->dma_general_buf = %p, fd = %d, size = %zu",
						pfb->dma_general_buf,
						vsi->general_buf_fd,
						pfb->dma_general_buf->size);
				} else {
					pfb->general_buf_fd = -1;
					vsi->general_buf_fd = -1;
					vsi->general_buf_size = 0;
					mtk_vcodec_debug(vcu,
						"no general buf dmabuf");
				}
			} else {
				vsi->dec.index = 0xFF;
				mtk_vcodec_err(vcu,
					"Cannot get frame buffer from V4l2\n");
			}
			mtk_vcodec_debug(vcu,
				"+ FB y_dma=%llx c_dma=%llx index:%d vdec_fb_va:%llx",
				(unsigned long long)vsi->dec.fb_dma[0],
				(unsigned long long)vsi->dec.fb_dma[1],
				vsi->dec.index,
				(unsigned long long)vsi->dec.vdec_fb_va);
			ret = 1;
			break;
		case VCU_IPIMSG_DEC_PUT_FRAME_BUFFER:
			mtk_vdec_put_fb(vcu->ctx, PUT_BUFFER_CALLBACK);
			ret = 1;
			break;
		case VCU_IPIMSG_DEC_SLICE_DONE_ISR:
			mtk_vcodec_err(vcu,
				"VCU_IPIMSG_DEC_SLICE_DONE_ISR not supported on 4.14 (no dma_resv_iter/fence)\n");
			break;
		default:
			mtk_vcodec_err(vcu, "invalid msg=%X", msg->msg_id);
			ret = 1;
			break;
		}
	}

	mtk_vcodec_debug(vcu, "- id=%X", msg->msg_id);

	/* deinit ack timeout case handling do not touch vdec_vcu_inst
	 * or memory used after freed
	 */
	if (msg->msg_id != VCU_IPIMSG_DEC_DEINIT_DONE) {
		vcu->signaled = 1;
		vcu->failure = msg->status;
	}

	return ret;
}

static int vcodec_vcu_send_msg(struct vdec_vcu_inst *vcu, void *msg, int len)
{
	int err;
	struct task_struct *task = NULL;
	struct files_struct *f = NULL;
	enum ipi_id ipi_id;
	unsigned int suspend_block_cnt = 0;

	mtk_vcodec_debug(vcu, "id=%X", *(uint32_t *)msg);
	if (vcu->abort)
		return -EIO;

	while (vcu->ctx->dev->is_codec_suspending == 1) {
		suspend_block_cnt++;
		if (suspend_block_cnt > SUSPEND_TIMEOUT_CNT) {
			mtk_v4l2_debug(4, "VDEC blocked by suspend\n");
			suspend_block_cnt = 0;
		}
		usleep_range(10000, 20000);
	}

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

	ipi_id = (*(__u32 *)msg == AP_IPIMSG_DEC_FRAME_BUFFER) ?
		IPI_VDEC_RESOURCE : vcu->id;
	err = vcu_ipi_send(vcu->dev, ipi_id, msg, len, vcu->ctx->dev);
	if (err) {
		mtk_vcodec_err(vcu, "send fail vcu_id=%d msg_id=%X status=%d",
			ipi_id, *(uint32_t *)msg, err);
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

	mtk_vcodec_vcu_link(vcu->ctx->dev, &vcu->list);

	err = vcu_ipi_register(vcu->dev, vcu->id, vcu->handler,
		NULL, vcu->ctx->dev);
	if (err != 0) {
		mtk_vcodec_err(vcu, "vcu_ipi_register %d fail status=%d",
			vcu->id, err);
		mtk_vcodec_vcu_unlink(vcu->ctx->dev, &vcu->list);
		return err;
	}

	err = vcu_ipi_register(vcu->dev, IPI_VDEC_RESOURCE, vcu->handler,
		NULL, vcu->ctx->dev);
	if (err != 0) {
		mtk_vcodec_err(vcu, "vcu_ipi_register resource fail status=%d",
			err);
		mtk_vcodec_vcu_unlink(vcu->ctx->dev, &vcu->list);
		return err;
	}

	memset(&msg, 0, sizeof(msg));
	msg.msg_id = AP_IPIMSG_DEC_INIT;
	msg.ctx_id = vcu->ctx->id;
	msg.ap_inst_addr = (u64)(unsigned int)vcu->ctx->id;

	mtk_vcodec_debug(vcu, "vdec_inst=%p ctx_id=%d svp_mode=%d",
		vcu, vcu->ctx->id, vcu->ctx->dec_params.svp_mode);

	vcu_dec_set_pid(vcu);

	err = vcodec_vcu_send_msg(vcu, (void *)&msg, sizeof(msg));
	if (err)
		mtk_vcodec_vcu_unlink(vcu->ctx->dev, &vcu->list);

	mtk_vcodec_debug(vcu, "- ret=%d", err);
	return err;
}

int vcu_dec_start(struct vdec_vcu_inst *vcu,
	unsigned int *data, unsigned int len,
	struct mtk_vcodec_mem *bs, struct vdec_fb *fb)
{
	struct vdec_ap_ipi_dec_start msg;
	unsigned int i;
	int err = 0;

	mtk_vcodec_debug_enter(vcu);

	if (len > ARRAY_SIZE(msg.data))
		return -EINVAL;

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

int vcu_dec_reset(struct vdec_vcu_inst *vcu, enum vdec_reset_type drain_type)
{
	struct vdec_ap_ipi_cmd msg;
	int err = 0;

	mtk_vcodec_debug_enter(vcu);
	mtk_vcodec_debug(vcu, "drain_type %d", drain_type);

	memset(&msg, 0, sizeof(msg));
	msg.msg_id = AP_IPIMSG_DEC_RESET;
	msg.ctx_id = vcu->ctx->id;
	msg.vcu_inst_addr = vcu->inst_addr;
	msg.drain_type = drain_type;

	err = vcodec_vcu_send_msg(vcu, (void *)&msg, sizeof(msg));
	mtk_vcodec_debug(vcu, "- ret=%d", err);
	return err;
}

int vcu_dec_query_cap(struct vdec_vcu_inst *vcu, unsigned int id, void *out)
{
	struct vdec_ap_ipi_query_cap msg;
	bool linked;
	int err = 0;

	mtk_vcodec_debug(vcu, "+ id=%X", AP_IPIMSG_DEC_QUERY_CAP);
	vcu->dev = vcu_get_plat_device(vcu->ctx->dev->plat_dev);
	if (vcu->dev == NULL) {
		mtk_vcodec_err(vcu, "vcu device is not ready");
		return -EPROBE_DEFER;
	}

	vcu->id = (vcu->id == IPI_VCU_INIT) ? IPI_VDEC_COMMON : vcu->id;
	vcu->handler = vcu_dec_ipi_handler;
	vcu->query_id = id;
	vcu->query_out = out;

	linked = mtk_vcodec_vcu_link(vcu->ctx->dev, &vcu->list);

	err = vcu_ipi_register(vcu->dev, vcu->id, vcu->handler,
		NULL, vcu->ctx->dev);
	if (err != 0) {
		mtk_vcodec_err(vcu, "vcu_ipi_register fail status=%d", err);
		vcu->query_out = NULL;
		if (linked)
			mtk_vcodec_vcu_unlink(vcu->ctx->dev, &vcu->list);
		return err;
	}

	memset(&msg, 0, sizeof(msg));
	msg.msg_id = AP_IPIMSG_DEC_QUERY_CAP;
	msg.id = id;
	msg.ctx_id = vcu->ctx->id;
	msg.ap_inst_addr = (u64)(unsigned int)vcu->ctx->id;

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
	unsigned int i;
	int err = 0;

	mtk_vcodec_debug(vcu, "+ id=%X", AP_IPIMSG_DEC_SET_PARAM);

	if (size > ARRAY_SIZE(msg.data))
		return -EINVAL;
	if (size > 0 && param_ptr == NULL)
		return -EINVAL;

	memset(&msg, 0, sizeof(msg));
	msg.msg_id = AP_IPIMSG_DEC_SET_PARAM;
	msg.id = id;
	msg.ctx_id = vcu->ctx->id;
	msg.vcu_inst_addr = vcu->inst_addr;
	for (i = 0; i < size; i++) {
		msg.data[i] = (__u32)(*(param_ptr + i));
		mtk_vcodec_debug(vcu, "msg.id = 0x%X, msg.data[%u]=%d",
			msg.id, i, msg.data[i]);
	}

	err = vcodec_vcu_send_msg(vcu, &msg, sizeof(msg));
	mtk_vcodec_debug(vcu, "- id=%X ret=%d", AP_IPIMSG_DEC_SET_PARAM, err);

	return err;
}

int vcu_dec_set_frame_buffer(struct vdec_vcu_inst *vcu, void *fb)
{
	int err = 0;
	struct vdec_ap_ipi_set_param msg;
	struct mtk_video_dec_buf *dst_buf_info = fb;
	struct vdec_ipi_fb ipi_fb;
	struct vdec_fb *pfb = NULL;
	bool dst_not_get = true;

	mtk_vcodec_debug(vcu, "+ id=%X", AP_IPIMSG_DEC_FRAME_BUFFER);

	memset(&msg, 0, sizeof(msg));
	memset(&ipi_fb, 0, sizeof(ipi_fb));
	msg.msg_id = AP_IPIMSG_DEC_FRAME_BUFFER;
	msg.id = 0;
	msg.ctx_id = vcu->ctx->id;
	msg.vcu_inst_addr = vcu->inst_addr;

	do {
		if (fb == NULL) {
			mtk_vcodec_debug(vcu, "send flush");
		} else {
			pfb = mtk_vcodec_get_fb(vcu->ctx);
			if (pfb == &dst_buf_info->frame_buffer)
				dst_not_get = false;
			if (pfb != NULL)
				ipi_fb.vdec_fb_va = mtk_vcodec_buf_to_id(
					vcu->ctx->fb_ids, pfb->index, pfb);
			else
				ipi_fb.vdec_fb_va = 0;
		}

		if (pfb != NULL) {
			ipi_fb.reserved = pfb->index;
			ipi_fb.y_fb_dma = (u64)pfb->fb_base[0].dma_addr;
			if (pfb->num_planes > 1)
				ipi_fb.c_fb_dma = (u64)pfb->fb_base[1].dma_addr;

			if (pfb->dma_general_buf != NULL) {
				ipi_fb.dma_general_addr = pfb->dma_general_addr;
				ipi_fb.general_size =
					(__s32)pfb->dma_general_buf->size;
				mtk_vcodec_debug(vcu,
					"FB id=%d dma_addr (%llx,%llx) dma_general_buf %p size %zu",
					pfb->index,
					(unsigned long long)ipi_fb.y_fb_dma,
					(unsigned long long)ipi_fb.c_fb_dma,
					pfb->dma_general_buf,
					pfb->dma_general_buf->size);
			} else {
				ipi_fb.dma_general_addr = (u64)-1;
				mtk_vcodec_debug(vcu,
					"FB id=%d dma_addr (%llx,%llx) no general buf",
					pfb->index,
					(unsigned long long)ipi_fb.y_fb_dma,
					(unsigned long long)ipi_fb.c_fb_dma);
			}
		}

		if (pfb != NULL || fb == NULL) {
			BUILD_BUG_ON(sizeof(ipi_fb) > sizeof(msg.data));
			memcpy(msg.data, &ipi_fb, sizeof(struct vdec_ipi_fb));
			err = vcodec_vcu_send_msg(vcu, &msg, sizeof(msg));
		}
	} while (pfb != NULL);

	if (fb != NULL && dst_not_get) {
		mtk_vcodec_debug(vcu,
			"warning: dst_buf_info->frame_buffer id=%d %p not get",
			dst_buf_info->frame_buffer.index,
			&dst_buf_info->frame_buffer);
	}

	mtk_vcodec_debug(vcu, "- id=%X ret=%d", AP_IPIMSG_DEC_FRAME_BUFFER, err);

	return err;
}
