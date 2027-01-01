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

#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <uapi/linux/mtk_vcu_controls.h>

#include "mtk_vcodec_intr.h"
#include "vdec_vcu_if.h"
#include "vdec_drv_base.h"
#include "mtk_vcodec_dec.h"
#include "mtk_vcodec_drv.h"
#include "vdec_drv_if.h"


static void put_fb_to_free(struct vdec_inst *inst, struct vdec_fb *fb)
{
	struct ring_fb_list *list;
	__u32 write_idx;
	__u32 count;

	if (fb == NULL || inst->vsi == NULL)
		return;

	list = &inst->vsi->list_free;
	count = READ_ONCE(list->count);
	write_idx = READ_ONCE(list->write_idx);
	if (count >= DEC_MAX_FB_NUM || write_idx >= DEC_MAX_FB_NUM) {
		mtk_vcodec_err(inst, "[FB] put fb free_list full/invalid (%u/%u)",
			count, write_idx);
		return;
	}

	mtk_vcodec_debug(inst, "[FB] put fb into free_list @(%p, %llx)",
		fb->fb_base[0].va, (unsigned long long)fb->fb_base[1].dma_addr);

	list->fb_list[write_idx].vdec_fb_va = mtk_vcodec_buf_to_id(
		inst->ctx->fb_ids, fb->index, fb);
	list->write_idx = (write_idx == DEC_MAX_FB_NUM - 1U) ?
		0U : write_idx + 1U;
	list->count = count + 1U;
}

static void get_pic_info(struct vdec_inst *inst, struct vdec_pic_info *pic)
{
	if (inst == NULL || inst->vsi == NULL)
		return;

	memcpy(pic, &inst->vsi->pic, sizeof(struct vdec_pic_info));

	mtk_vcodec_debug(inst,
		"pic(%d, %d), buf(%d, %d), bitdepth = %d, fourcc = %d\n",
		pic->pic_w, pic->pic_h, pic->buf_w, pic->buf_h,
		pic->bitdepth, pic->fourcc);
	mtk_vcodec_debug(inst, "Y/C(%d, %d)", pic->fb_sz[0], pic->fb_sz[1]);
}

static void get_crop_info(struct vdec_inst *inst, struct v4l2_crop *cr)
{
	if (inst == NULL || inst->vsi == NULL)
		return;

	cr->c.left   = inst->vsi->crop.left;
	cr->c.top    = inst->vsi->crop.top;
	cr->c.width  = inst->vsi->crop.width;
	cr->c.height = inst->vsi->crop.height;
	mtk_vcodec_debug(inst, "l=%d, t=%d, w=%d, h=%d",
		cr->c.left, cr->c.top, cr->c.width, cr->c.height);
}

static void get_dpb_size(struct vdec_inst *inst, unsigned int *dpb_sz)
{
	if (inst == NULL || inst->vsi == NULL)
		return;

	*dpb_sz = inst->vsi->dec.dpb_sz;
	mtk_vcodec_debug(inst, "sz=%d", *dpb_sz);
}

static int vdec_init(struct mtk_vcodec_ctx *ctx, unsigned long *h_vdec)
{
	struct vdec_inst *inst = NULL;
	int err = 0;

	inst = kzalloc(sizeof(*inst), GFP_KERNEL);
	if (!inst)
		return -ENOMEM;
	if (!ctx) {
		err = -ENOMEM;
		goto error_free_inst;
	}

	inst->ctx = ctx;
	inst->vcu.id = IPI_VDEC_COMMON;
	inst->vcu.dev = vcu_get_plat_device(ctx->dev->plat_dev);
	if (inst->vcu.dev == NULL) {
		mtk_vcodec_err(inst, "vcu device is not ready");
		err = -EPROBE_DEFER;
		goto error_free_inst;
	}

	inst->vcu.ctx = ctx;
	inst->vcu.handler = vcu_dec_ipi_handler;

	err = vcu_dec_init(&inst->vcu);
	if (err != 0) {
		mtk_vcodec_err(inst, "%s err=%d", __func__, err);
		goto error_free_inst;
	}

	inst->vsi = (struct vdec_vsi *)inst->vcu.vsi;
	if (inst->vsi == NULL) {
		mtk_vcodec_err(inst, "vsi is NULL");
		vcu_dec_deinit(&inst->vcu);
		err = -EINVAL;
		goto error_free_inst;
	}
	ctx->input_driven = inst->vsi->input_driven;
	ctx->output_async = inst->vsi->output_async;

	mtk_vcodec_debug(inst, "Decoder Instance >> %p", inst);

	*h_vdec = (unsigned long)inst;
	return 0;

error_free_inst:
	if (ctx)
		mtk_vcodec_vcu_unlink(ctx->dev, &inst->vcu.list);
	kfree(inst);
	*h_vdec = (unsigned long)NULL;

	return err;
}

static void vdec_deinit(unsigned long h_vdec)
{
	struct vdec_inst *inst = (struct vdec_inst *)h_vdec;

	mtk_vcodec_debug_enter(inst);

	vcu_dec_deinit(&inst->vcu);
	mtk_vcodec_vcu_unlink(inst->ctx->dev, &inst->vcu.list);

	kfree(inst);
}

static int vdec_flush(unsigned long h_vdec, struct vdec_fb *fb,
	enum vdec_flush_type type)
{
	struct vdec_inst *inst = (struct vdec_inst *)h_vdec;
	struct vdec_vcu_inst *vcu = &inst->vcu;
	int ret;

	mtk_vcodec_debug(inst, "+ flush with type %d", type);

	if (inst->vsi == NULL)
		return -EINVAL;

	inst->vsi->flush_type = (__u8)type;
	if (fb == NULL)
		ret = vcu_dec_reset(vcu, VDEC_FLUSH);
	else if (fb->status == 0)
		ret = vcu_dec_reset(vcu, VDEC_DRAIN);
	else
		ret = vcu_dec_reset(vcu, VDEC_DRAIN_EOS);

	inst->ctx->input_driven = inst->vsi->input_driven;
	inst->ctx->output_async = inst->vsi->output_async;

	mtk_vcodec_debug(inst, "- flush ret %d", ret);
	return ret;
}

static int vdec_decode(unsigned long h_vdec, struct mtk_vcodec_mem *bs,
	struct vdec_fb *fb, unsigned int *src_chg)
{
	struct vdec_inst *inst = (struct vdec_inst *)h_vdec;
	struct vdec_vcu_inst *vcu = &inst->vcu;
	int ret = 0;
	unsigned int data[6];
	uint64_t fb_dma[VIDEO_MAX_PLANES] = { 0 };
	uint32_t num_planes;
	unsigned int i = 0;
#if defined(DEBUG)
	unsigned int bs_fourcc = inst->ctx->q_data[MTK_Q_DATA_SRC].fmt->fourcc;
	unsigned int fm_fourcc = inst->ctx->q_data[MTK_Q_DATA_DST].fmt->fourcc;
#endif
	unsigned int *errormap_info = &inst->ctx->errormap_info[0];

	if (inst->vsi == NULL)
		return -EINVAL;

	num_planes = fb ? inst->vsi->dec.fb_num_planes : 0U;
	if (num_planes > VIDEO_MAX_PLANES)
		num_planes = VIDEO_MAX_PLANES;

	for (i = 0; i < num_planes; i++)
		fb_dma[i] = (u64)fb->fb_base[i].dma_addr;

	mtk_vcodec_debug(inst, "+ [%d] FB y_dma=%llx c_dma=%llx va=%p num_planes %d",
		inst->num_nalu,
		(unsigned long long)fb_dma[0],
		(unsigned long long)fb_dma[1], fb, num_planes);

	/* bs == NULL means reset/flush decoder */
	if (bs == NULL)
		return vdec_flush(h_vdec, fb, FLUSH_BITSTREAM | FLUSH_FRAME);

	mtk_vcodec_debug(inst, "+ BS dma=0x%llx dmabuf=%p format=%c%c%c%c",
		(unsigned long long)bs->dma_addr, bs->dmabuf,
		bs_fourcc & 0xFF, (bs_fourcc >> 8) & 0xFF,
		(bs_fourcc >> 16) & 0xFF, (bs_fourcc >> 24) & 0xFF);

	inst->vsi->dec.vdec_bs_va = mtk_vcodec_buf_to_id(
		inst->ctx->bs_ids, bs->index, bs);
	inst->vsi->dec.bs_dma = (uint64_t)bs->dma_addr;

	for (i = 0; i < num_planes; i++)
		inst->vsi->dec.fb_dma[i] = fb_dma[i];

	if (inst->vsi->input_driven == NON_INPUT_DRIVEN) {
		inst->vsi->dec.vdec_fb_va = 0;
		inst->vsi->dec.index = 0xFF;
	}
	if (fb != NULL) {
		inst->vsi->dec.vdec_fb_va = mtk_vcodec_buf_to_id(
			inst->ctx->fb_ids, fb->index, fb);
		inst->vsi->dec.index = fb->index;
		if (fb->dma_general_buf != NULL) {
			inst->vsi->general_buf_fd = fb->general_buf_fd;
			inst->vsi->general_buf_size =
				(__u32)fb->dma_general_buf->size;
			inst->vsi->general_buf_dma = fb->dma_general_addr;
			mtk_vcodec_debug(inst,
				"dma_general_buf dma_buf=%p fd=%d dma=%llx size=%zu",
				fb->dma_general_buf, inst->vsi->general_buf_fd,
				(unsigned long long)inst->vsi->general_buf_dma,
				fb->dma_general_buf->size);
		} else {
			fb->general_buf_fd = -1;
			inst->vsi->general_buf_fd = -1;
			inst->vsi->general_buf_size = 0;
			mtk_vcodec_debug(inst, "no general buf dmabuf");
		}
		inst->vsi->meta_buf_fd = -1;
		inst->vsi->meta_buf_size = 0;
	}

	inst->vsi->dec_params.queued_frame_buf_count =
		inst->ctx->dec_params.queued_frame_buf_count;
	inst->vsi->dec.timestamp = inst->ctx->dec_params.timestamp;

	mtk_vcodec_debug(inst,
		"+ FB y_dma=%llx c_dma=%llx BS dma=%llx format=%c%c%c%c",
		(unsigned long long)inst->vsi->dec.fb_dma[0],
		(unsigned long long)inst->vsi->dec.fb_dma[1],
		(unsigned long long)inst->vsi->dec.bs_dma,
		fm_fourcc & 0xFF, (fm_fourcc >> 8) & 0xFF,
		(fm_fourcc >> 16) & 0xFF, (fm_fourcc >> 24) & 0xFF);

	data[0] = (unsigned int)bs->size;
	data[1] = (unsigned int)bs->length;
	data[2] = (unsigned int)bs->flags;
	data[3] = inst->ctx->dec_params.fixed_max_frame_size_width;
	data[4] = inst->ctx->dec_params.fixed_max_frame_size_height;
	data[5] = 0;
	ret = vcu_dec_start(vcu, data, 6, bs, fb);

	*src_chg = inst->vsi->dec.vdec_changed_info;
	*(errormap_info + bs->index % VB2_MAX_FRAME) =
		inst->vsi->dec.error_map;

	if ((*src_chg & VDEC_NEED_SEQ_HEADER) != 0U)
		mtk_vcodec_err(inst, "- need first seq header -");
	else if ((*src_chg & VDEC_RES_CHANGE) != 0U)
		mtk_vcodec_debug(inst, "- resolution changed -");
	else if ((*src_chg & VDEC_HW_NOT_SUPPORT) != 0U)
		mtk_vcodec_err(inst, "- unsupported -");
	/* ack timeout means vpud has crashed */
	if (ret == -EIO) {
		mtk_vcodec_err(inst, "- IPI msg ack timeout -");
		*src_chg = *src_chg | VDEC_HW_NOT_SUPPORT;
	}

	if (ret < 0 || ((*src_chg & VDEC_HW_NOT_SUPPORT) != 0U) ||
	    ((*src_chg & VDEC_NEED_SEQ_HEADER) != 0U))
		goto err_free_fb_out;

	inst->ctx->input_driven = inst->vsi->input_driven;
	inst->ctx->output_async = inst->vsi->output_async;
	inst->num_nalu++;
	return ret;

err_free_fb_out:
	put_fb_to_free(inst, fb);
	mtk_vcodec_debug(inst, "\n - NALU[%d] err=%d -\n", inst->num_nalu, ret);
	return ret;
}

static void vdec_get_bs(struct vdec_inst *inst,
	struct ring_bs_list *list, struct mtk_vcodec_mem **out_bs)
{
	__u32 read_idx;
	__u32 count;
	u64 bs_index;
	struct mtk_vcodec_mem *bs;

	*out_bs = NULL;
	count = READ_ONCE(list->count);
	read_idx = READ_ONCE(list->read_idx);
	if (count > DEC_MAX_BS_NUM || read_idx >= DEC_MAX_BS_NUM) {
		mtk_vcodec_err(inst, "bs list invalid (count %u read_idx %u)",
			count, read_idx);
		list->read_idx = 0;
		list->write_idx = 0;
		list->count = 0;
		return;
	}

	while (count > 0) {
		bs_index = READ_ONCE(list->vdec_bs_va_list[read_idx]);
		bs = mtk_vcodec_id_to_buf(inst->ctx->bs_ids, bs_index);
		read_idx = (read_idx == DEC_MAX_BS_NUM - 1U) ?
			0U : read_idx + 1U;
		count--;
		if (bs != NULL) {
			*out_bs = bs;
			mtk_vcodec_debug(inst, "[BS] get free bs %llu %p",
				(unsigned long long)bs_index, bs);
			break;
		}
		mtk_vcodec_err(inst, "free bs list bs_index %llu invalid",
			(unsigned long long)bs_index);
	}

	list->read_idx = read_idx;
	list->count = count;
}

static void vdec_get_fb(struct vdec_inst *inst,
	struct ring_fb_list *list, bool disp_list, struct vdec_fb **out_fb)
{
	__u32 read_idx;
	__u32 write_idx;
	__u32 count;
	u64 fb_index;
	struct vdec_fb_entry *entry;
	struct vdec_fb *fb;

	*out_fb = NULL;
	count = READ_ONCE(list->count);
	read_idx = READ_ONCE(list->read_idx);
	write_idx = READ_ONCE(list->write_idx);
	if (count > DEC_MAX_FB_NUM || read_idx >= DEC_MAX_FB_NUM ||
	    write_idx >= DEC_MAX_FB_NUM) {
		mtk_vcodec_err(inst,
			"list count %u invalid (write_idx %u read_idx %u)",
			count, write_idx, read_idx);
		if (write_idx >= DEC_MAX_FB_NUM || read_idx >= DEC_MAX_FB_NUM) {
			write_idx = 0;
			read_idx = 0;
			list->write_idx = 0;
			list->read_idx = 0;
		}
		if (write_idx >= read_idx)
			count = write_idx - read_idx;
		else
			count = write_idx + DEC_MAX_FB_NUM - read_idx;
		list->count = count;
	}

	if (count == 0) {
		mtk_vcodec_debug(inst, "[FB] there is no %s fb",
			disp_list ? "disp" : "free");
		return;
	}

	while (count > 0) {
		entry = &list->fb_list[read_idx];
		fb_index = READ_ONCE(entry->vdec_fb_va);
		fb = mtk_vcodec_id_to_buf(inst->ctx->fb_ids, fb_index);
		if (fb != NULL) {
			fb->timestamp = READ_ONCE(entry->timestamp);
			fb->field = READ_ONCE(entry->field);
			fb->frame_type = READ_ONCE(entry->frame_type);

			if (disp_list) {
				fb->status |= FB_ST_DISPLAY;
				if (READ_ONCE(entry->flags) &
				    VDEC_FB_NO_GENERATED)
					fb->status |= FB_ST_NO_GENERATED;
				if (READ_ONCE(entry->flags) &
				    VDEC_FB_CROP_CHANGED)
					fb->status |= FB_ST_CROP_CHANGED;
			} else {
				fb->status |= FB_ST_FREE;
				if (READ_ONCE(entry->flags) & VDEC_FB_EOS)
					fb->status |= FB_ST_EOS;
			}

			*out_fb = fb;
			mtk_vcodec_debug(inst,
				"[FB] get %s fb st=%x id=%u ts=%llu idx=%llu %p",
				disp_list ? "disp" : "free", fb->status,
				read_idx, (unsigned long long)fb->timestamp,
				(unsigned long long)fb_index, fb);
			read_idx = (read_idx == DEC_MAX_FB_NUM - 1U) ?
				0U : read_idx + 1U;
			count--;
			break;
		}
		mtk_vcodec_err(inst,
			"%s fb list read_idx %u fb_index %llu invalid",
			disp_list ? "disp" : "free", read_idx,
			(unsigned long long)fb_index);
		read_idx = (read_idx == DEC_MAX_FB_NUM - 1U) ?
			0U : read_idx + 1U;
		count--;
	}

	list->read_idx = read_idx;
	list->count = count;
}

static void get_supported_format(struct vdec_inst *inst,
	struct mtk_video_fmt *video_fmt)
{
	unsigned int i = 0;

	inst->vcu.ctx = inst->ctx;
	vcu_dec_query_cap(&inst->vcu, GET_PARAM_VDEC_CAP_SUPPORTED_FORMATS,
		video_fmt);
	for (i = 0; i < MTK_MAX_DEC_CODECS_SUPPORT; i++) {
		if (video_fmt[i].fourcc != 0) {
			mtk_vcodec_debug(inst,
				"video_formats[%d] fourcc %d type %d num_planes %d\n",
				i, video_fmt[i].fourcc, video_fmt[i].type,
				video_fmt[i].num_planes);
		}
	}
}

static void get_supported_frame_intervals(struct vdec_inst *inst,
	struct mtk_video_frame_frameintervals *f_ints)
{
	inst->vcu.ctx = inst->ctx;
	vcu_dec_query_cap(&inst->vcu, GET_PARAM_VDEC_CAP_FRAMEINTERVALS,
		f_ints);
}

static void get_frame_sizes(struct vdec_inst *inst,
	struct mtk_codec_framesizes *codec_framesizes)
{
	unsigned int i = 0;

	inst->vcu.ctx = inst->ctx;
	vcu_dec_query_cap(&inst->vcu, GET_PARAM_VDEC_CAP_FRAME_SIZES,
		codec_framesizes);
	for (i = 0; i < MTK_MAX_DEC_CODECS_SUPPORT; i++) {
		if (codec_framesizes[i].fourcc != 0) {
			mtk_vcodec_debug(inst,
				"codec_fs[%d] fourcc %d s %d %d %d %d %d %d P %d L %d\n",
				i, codec_framesizes[i].fourcc,
				codec_framesizes[i].stepwise.min_width,
				codec_framesizes[i].stepwise.max_width,
				codec_framesizes[i].stepwise.step_width,
				codec_framesizes[i].stepwise.min_height,
				codec_framesizes[i].stepwise.max_height,
				codec_framesizes[i].stepwise.step_height,
				codec_framesizes[i].profile,
				codec_framesizes[i].level);
		}
	}
}

static void get_color_desc(struct vdec_inst *inst,
	struct mtk_color_desc *color_desc)
{
	inst->vcu.ctx = inst->ctx;
	memcpy(color_desc, &inst->vsi->color_desc, sizeof(*color_desc));
}

static void get_aspect_ratio(struct vdec_inst *inst, unsigned int *aspect_ratio)
{
	if (inst->vsi == NULL)
		return;
	inst->vcu.ctx = inst->ctx;
	*aspect_ratio = inst->vsi->aspect_ratio;
}

static void get_supported_fix_buffers(struct vdec_inst *inst,
	unsigned int *supported)
{
	inst->vcu.ctx = inst->ctx;
	if (inst->vsi != NULL)
		*supported = inst->vsi->fix_buffers;
}

static void get_interlacing(struct vdec_inst *inst, unsigned int *interlacing)
{
	inst->vcu.ctx = inst->ctx;
	if (inst->vsi != NULL)
		*interlacing = inst->vsi->interlacing;
}

static void get_interlacing_fieldseq(struct vdec_inst *inst,
	unsigned int *bottom_first)
{
	inst->vcu.ctx = inst->ctx;
	if (inst->vsi != NULL)
		*bottom_first = inst->vsi->interlacing_fieldseq;
}

static void get_codec_type(struct vdec_inst *inst, unsigned int *codec_type)
{
	inst->vcu.ctx = inst->ctx;
	if (inst->vsi != NULL)
		*codec_type = inst->vsi->codec_type;
}

static void get_input_driven(struct vdec_inst *inst, unsigned int *input_driven)
{
	inst->vcu.ctx = inst->ctx;
	if (inst->vsi != NULL)
		*input_driven = inst->vsi->input_driven;
}

static void get_output_async(struct vdec_inst *inst, bool *output_async)
{
	inst->vcu.ctx = inst->ctx;
	if (inst->vsi != NULL)
		*output_async = inst->vsi->output_async != 0;
}

static void get_low_pw_mode(struct vdec_inst *inst, unsigned int *low_pw_mode)
{
	inst->vcu.ctx = inst->ctx;
	if (inst->vsi != NULL)
		*low_pw_mode = inst->vsi->low_pw_mode;
}

static void get_frame_interval(struct vdec_inst *inst,
	struct v4l2_fract *time_per_frame)
{
	inst->vcu.ctx = inst->ctx;
	if (inst->vsi != NULL)
		memcpy(time_per_frame, &inst->vsi->time_per_frame,
			sizeof(struct v4l2_fract));
}

static void get_res_info(struct vdec_inst *inst,
	struct vdec_resource_info *res_info)
{
	if (inst->vsi != NULL)
		memcpy(res_info, &inst->vsi->res_info,
			sizeof(struct vdec_resource_info));
}

static void get_bandwidth_info(struct vdec_inst *inst,
	struct vdec_bandwidth_info *bandwidth_info)
{
	if (inst->vsi != NULL)
		memcpy(bandwidth_info, &inst->vsi->bandwidth_info,
			sizeof(struct vdec_bandwidth_info));
}

static void get_max_buf_sizes(struct vdec_inst *inst,
	struct vdec_max_buf_info *max_buf_info)
{
	inst->vcu.ctx = inst->ctx;
	vcu_dec_query_cap(&inst->vcu, GET_PARAM_VDEC_CAP_MAX_BUF_INFO,
		max_buf_info);
}

static void get_trick_mode(struct vdec_inst *inst, unsigned int *trick_mode)
{
	inst->vcu.ctx = inst->ctx;
	if (inst->vsi != NULL)
		*trick_mode = inst->vsi->trick_mode;
}

static int vdec_get_param(unsigned long h_vdec,
	enum vdec_get_param_type type, void *out)
{
	struct vdec_inst *inst = (struct vdec_inst *)h_vdec;
	int ret = 0;

	if (inst == NULL)
		return -EINVAL;

	switch (type) {
	case GET_PARAM_FREE_BITSTREAM_BUFFER:
		if (inst->vsi == NULL)
			return -EINVAL;
		vdec_get_bs(inst, &inst->vsi->list_free_bs, out);
		break;
	case GET_PARAM_DISP_FRAME_BUFFER:
		if (inst->vsi == NULL)
			return -EINVAL;
		vdec_get_fb(inst, &inst->vsi->list_disp, true, out);
		break;
	case GET_PARAM_FREE_FRAME_BUFFER:
		if (inst->vsi == NULL)
			return -EINVAL;
		vdec_get_fb(inst, &inst->vsi->list_free, false, out);
		break;
	case GET_PARAM_PIC_INFO:
		get_pic_info(inst, out);
		break;
	case GET_PARAM_DPB_SIZE:
		get_dpb_size(inst, out);
		break;
	case GET_PARAM_CROP_INFO:
		get_crop_info(inst, out);
		break;
	case GET_PARAM_VDEC_CAP_SUPPORTED_FORMATS:
		get_supported_format(inst, out);
		break;
	case GET_PARAM_VDEC_CAP_FRAME_SIZES:
		get_frame_sizes(inst, out);
		break;
	case GET_PARAM_COLOR_DESC:
		if (inst->vsi == NULL)
			return -EINVAL;
		get_color_desc(inst, out);
		break;
	case GET_PARAM_ASPECT_RATIO:
		get_aspect_ratio(inst, out);
		break;
	case GET_PARAM_PLATFORM_SUPPORTED_FIX_BUFFERS:
		get_supported_fix_buffers(inst, out);
		break;
	case GET_PARAM_PLATFORM_SUPPORTED_FIX_BUFFERS_SVP:
		/* 6.6 wire VSI removed fix_buffers_svp */
		*(unsigned int *)out = 0;
		break;
	case GET_PARAM_INTERLACING:
		get_interlacing(inst, out);
		break;
	case GET_PARAM_CODEC_TYPE:
		get_codec_type(inst, out);
		break;
	case GET_PARAM_INPUT_DRIVEN:
		get_input_driven(inst, out);
		break;
	case GET_PARAM_OUTPUT_ASYNC:
		get_output_async(inst, out);
		break;
	case GET_PARAM_LOW_POWER_MODE:
		get_low_pw_mode(inst, out);
		break;
	case GET_PARAM_INTERLACING_FIELD_SEQ:
		get_interlacing_fieldseq(inst, out);
		break;
	case GET_PARAM_FRAME_INTERVAL:
		get_frame_interval(inst, out);
		break;
	case GET_PARAM_VDEC_CAP_FRAMEINTERVALS:
		get_supported_frame_intervals(inst, out);
		break;
	case GET_PARAM_VDEC_VCU_VPUD_LOG:
		vcu_get_log(out, LOG_INFO_SIZE);
		break;
	case GET_PARAM_RES_INFO:
		get_res_info(inst, out);
		break;
	case GET_PARAM_BANDWIDTH_INFO:
		get_bandwidth_info(inst, out);
		break;
	case GET_PARAM_VDEC_CAP_MAX_BUF_INFO:
		get_max_buf_sizes(inst, out);
		break;
	case GET_PARAM_TRICK_MODE:
		get_trick_mode(inst, out);
		break;
	default:
		mtk_vcodec_err(inst, "invalid get parameter type=%d", type);
		ret = -EINVAL;
		break;
	}

	return ret;
}

static int vdec_set_param(unsigned long h_vdec,
	enum vdec_set_param_type type, void *in)
{
	struct vdec_inst *inst = (struct vdec_inst *)h_vdec;
	unsigned long *param_ptr = (unsigned long *)in;
	const char *path;
	size_t size;
	int ret = 0;

	if (inst == NULL)
		return -EINVAL;

	switch (type) {
	case SET_PARAM_FRAME_BUFFER:
		vcu_dec_set_frame_buffer(&inst->vcu, in);
		break;
	case SET_PARAM_SET_FIXED_MAX_OUTPUT_BUFFER:
		if (inst->vsi == NULL)
			return -EINVAL;
		inst->vsi->dec_params.fixed_max_frame_size_width =
			(__u32)(*param_ptr);
		inst->vsi->dec_params.fixed_max_frame_size_height =
			(__u32)(*(param_ptr + 1));
		inst->vsi->dec_params.dec_param_change |=
			VDEC_WIRE_FIXED_MAX_FRAME_SIZE;
		break;
	case SET_PARAM_DECODE_MODE:
		if (inst->vsi == NULL)
			return -EINVAL;
		inst->vsi->dec_params.decode_mode = (__u32)(*param_ptr);
		inst->vsi->dec_params.dec_param_change |=
			VDEC_WIRE_DECODE_MODE;
		break;
	case SET_PARAM_WAIT_KEY_FRAME:
		if (inst->vsi == NULL)
			return -EINVAL;
		inst->vsi->dec_params.wait_key_frame = (__u32)(*param_ptr);
		inst->vsi->dec_params.dec_param_change |=
			VDEC_WIRE_WAIT_KEY_FRAME;
		break;
	case SET_PARAM_DECODE_ERROR_HANDLE_MODE:
		if (inst->vsi == NULL)
			return -EINVAL;
		inst->vsi->dec_params.decode_error_handle_mode =
			(__u32)(*param_ptr);
		inst->vsi->dec_params.dec_param_change |=
			VDEC_WIRE_DECODE_ERROR_HANDLE_MODE;
		break;
	case SET_PARAM_OPERATING_RATE:
		if (inst->vsi == NULL)
			return -EINVAL;
		inst->vsi->dec_params.operating_rate = (__u32)(*param_ptr);
		inst->vsi->dec_params.dec_param_change |=
			VDEC_WIRE_OPERATING_RATE;
		break;
	case SET_PARAM_DEC_PARAMS:
	case SET_PARAM_PUT_FB:
		ret = vcu_dec_set_param(&inst->vcu, (unsigned int)type, in, 0);
		break;
	case SET_PARAM_TOTAL_BITSTREAM_BUFQ_COUNT:
	case SET_PARAM_SET_DV:
	case SET_PARAM_NO_REORDER:
	case SET_PARAM_PER_FRAME_SUBSAMPLE_MODE:
	case SET_PARAM_VPEEK_MODE:
	case SET_PARAM_VDEC_PLUS_DROP_RATIO:
	case SET_PARAM_CONTAINER_FRAMERATE:
	case SET_PARAM_DISABLE_DEBLOCK:
	case SET_PARAM_VDEC_LINECOUNT_THRESHOLD:
	case SET_PARAM_COMPRESSED_MODE:
		ret = vcu_dec_set_param(&inst->vcu, (unsigned int)type, in, 1U);
		break;
	case SET_PARAM_TOTAL_FRAME_BUFQ_COUNT:
		if (inst->vsi == NULL)
			return -EINVAL;
		if (inst->vsi->codec_type == 1)
			ret = vcu_dec_set_param(&inst->vcu, (unsigned int)type,
				in, 1U);
		break;
	case SET_PARAM_CRC_PATH:
		if (inst->vsi == NULL || in == NULL)
			return -EINVAL;
		path = (const char *)*(uintptr_t *)in;
		if (path == NULL)
			return -EINVAL;
		size = strnlen(path, sizeof(inst->vsi->crc_path) - 1);
		memset(inst->vsi->crc_path, 0, sizeof(inst->vsi->crc_path));
		memcpy(inst->vsi->crc_path, path, size);
		break;
	case SET_PARAM_GOLDEN_PATH:
		if (inst->vsi == NULL || in == NULL)
			return -EINVAL;
		path = (const char *)*(uintptr_t *)in;
		if (path == NULL)
			return -EINVAL;
		size = strnlen(path, sizeof(inst->vsi->golden_path) - 1);
		memset(inst->vsi->golden_path, 0,
			sizeof(inst->vsi->golden_path));
		memcpy(inst->vsi->golden_path, path, size);
		break;
	case SET_PARAM_FB_NUM_PLANES:
		if (inst->vsi == NULL)
			return -EINVAL;
		inst->vsi->dec.fb_num_planes = *(unsigned int *)in;
		break;
	case SET_PARAM_VDEC_PROPERTY:
		mtk_vcodec_err(inst, "VCU not support SET_PARAM_VDEC_PROPERTY\n");
		break;
	case SET_PARAM_CROP_INFO:
		if (inst->vsi == NULL)
			return -EINVAL;
		memcpy(&inst->vsi->crop, (struct v4l2_rect *)in,
			sizeof(struct v4l2_rect));
		break;
	case SET_PARAM_HDR10_INFO: {
		struct v4l2_vdec_hdr10_info *hdr10_info = in;

		if (inst->vsi == NULL)
			return -EINVAL;
		memcpy(&inst->vsi->hdr10_info, hdr10_info,
			sizeof(struct v4l2_vdec_hdr10_info));
		inst->vsi->hdr10_info_valid = 1;
		break;
	}
	case SET_PARAM_TRICK_MODE:
		if (inst->vsi == NULL)
			return -EINVAL;
		inst->vsi->trick_mode = (__u8)(*(unsigned int *)in);
		break;
	case SET_PARAM_VDEC_VCU_VPUD_LOG:
		ret = vcu_set_log((char *)in);
		break;
	case SET_PARAM_VDEC_IN_GROUP:
		if (inst->vsi == NULL)
			return -EINVAL;
		inst->vsi->in_group = (in != NULL) ? 1 : 0;
		break;
	case SET_PARAM_ACQUIRE_RESOURCE: {
		struct v4l2_vdec_resource_parameter *res_param = in;
		struct v4l2_fract *framerate = &res_param->frame_rate;
		unsigned long in_vcu[4] = { 0 };

		in_vcu[0] = res_param->width;
		in_vcu[1] = res_param->height;
		if (framerate->denominator)
			in_vcu[2] = (framerate->numerator +
				framerate->denominator / 2) /
				framerate->denominator;
		in_vcu[3] = res_param->priority;
		ret = vcu_dec_set_param(&inst->vcu, (unsigned int)type,
			in_vcu, 4U);
		break;
	}
	case SET_PARAM_LOW_LATENCY: {
		struct v4l2_vdec_low_latency_parameter *low_latency_param = in;
		unsigned long in_vcu[2] = { 0 };

		in_vcu[0] = low_latency_param->slice_count;
		in_vcu[1] = low_latency_param->racing_display;
		ret = vcu_dec_set_param(&inst->vcu, (unsigned int)type,
			in_vcu, 2U);
		break;
	}
	case SET_PARAM_FRAME_SIZE:
	case SET_PARAM_UFO_MODE:
	case SET_PARAM_NAL_SIZE_LENGTH:
		mtk_vcodec_debug(inst, "4.14-only param %d ignored for 6.6 vpud",
			type);
		break;
	default:
		mtk_vcodec_err(inst, "invalid set parameter type=%d\n", type);
		ret = -EINVAL;
		break;
	}

	return ret;
}

static struct vdec_common_if vdec_if = {
	vdec_init,
	vdec_decode,
	vdec_get_param,
	vdec_set_param,
	vdec_deinit,
};

struct vdec_common_if *get_dec_common_if(void)
{
	return &vdec_if;
}
