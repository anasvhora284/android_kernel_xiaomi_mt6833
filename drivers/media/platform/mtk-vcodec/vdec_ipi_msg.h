/*
 * Copyright (c) 2016 MediaTek Inc.
 * Author: PC Chen <pc.chen@mediatek.com>
 *
 * This program is free software; you can redistribute it and/or
 * modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#ifndef _VDEC_IPI_MSG_H_
#define _VDEC_IPI_MSG_H_
#include "vcodec_ipi_msg.h"

#define MTK_MAX_DEC_CODECS_SUPPORT       (128)
#define DEC_MAX_FB_NUM              VCU_RING_SIZE
#define DEC_MAX_BS_NUM              VCU_RING_SIZE

/**
 * enum vdec_src_chg_type - decoder src change type
 * @VDEC_NO_CHANGE      : no change
 * @VDEC_RES_CHANGE     : resolution change
 * @VDEC_REALLOC_MV_BUF : realloc mv buf
 * @VDEC_HW_NOT_SUPPORT : hw not support
 * @VDEC_NEED_MORE_OUTPUT_BUF: bs need more fm buffer to decode
 *          kernel should send the same bs buffer again with new fm buffer
 * @VDEC_CROP_CHANGED: notification to update frame crop info
 */
enum vdec_src_chg_type {
	VDEC_NO_CHANGE              = (0 << 0),
	VDEC_RES_CHANGE             = (1 << 0),
	VDEC_REALLOC_MV_BUF         = (1 << 1),
	VDEC_HW_NOT_SUPPORT         = (1 << 2),
	VDEC_NEED_SEQ_HEADER        = (1 << 3),
	VDEC_NEED_MORE_OUTPUT_BUF   = (1 << 4),
	VDEC_CROP_CHANGED           = (1 << 5),
	VDEC_OUTPUT_NOT_GENERATED     = (1 << 6),
};

enum vdec_ipi_msg_status {
	VDEC_IPI_MSG_STATUS_OK      = 0,
	VDEC_IPI_MSG_STATUS_FAIL    = -1,
	VDEC_IPI_MSG_STATUS_MAX_INST    = -2,
	VDEC_IPI_MSG_STATUS_ILSEQ   = -3,
	VDEC_IPI_MSG_STATUS_INVALID_ID  = -4,
	VDEC_IPI_MSG_STATUS_DMA_FAIL    = -5,
};

enum vdec_ipi_msgid {
	/* AP to daemon, header is struct vdec_ap_ipi_cmd's first 16 bytes */
	AP_IPIMSG_DEC_INIT = 0xA000,
	AP_IPIMSG_DEC_START,
	AP_IPIMSG_DEC_DEINIT,
	AP_IPIMSG_DEC_RESET,
	AP_IPIMSG_DEC_SET_PARAM,
	AP_IPIMSG_DEC_QUERY_CAP = 0xA100,

	/* daemon acks of the above */
	VCU_IPIMSG_DEC_INIT_ACK = 0xB000,
	VCU_IPIMSG_DEC_START_ACK,
	VCU_IPIMSG_DEC_DEINIT_ACK,
	VCU_IPIMSG_DEC_RESET_ACK,
	VCU_IPIMSG_DEC_SET_PARAM_ACK,
	VCU_IPIMSG_DEC_QUERY_CAP_ACK = 0xB100,

	/* daemon requests; none of these acks a pending AP message */
	VCU_IPIMSG_DEC_PUT_FRAME_BUFFER = 0xC000,
	VCU_IPIMSG_DEC_LOCK_CORE,
	VCU_IPIMSG_DEC_UNLOCK_CORE,
	VCU_IPIMSG_DEC_LOCK_LAT,
	VCU_IPIMSG_DEC_UNLOCK_LAT,
	VCU_IPIMSG_DEC_MEM_ALLOC,
	VCU_IPIMSG_DEC_MEM_FREE,
	VCU_IPIMSG_DEC_WAITISR,
	VCU_IPIMSG_DEC_CHECK_CODEC_ID,
	VCU_IPIMSG_DEC_GET_KERNEL_PARAM,
	VCU_IPIMSG_DEC_SMI_DBG_DUMP,
	VCU_IPIMSG_DEC_GET_FRAME_BUFFER,
};
#define VCU_IPIMSG_DEC_SEND_BASE VCU_IPIMSG_DEC_PUT_FRAME_BUFFER

/* drain_type of AP_IPIMSG_DEC_RESET and vsi->flush_type */
#define VDEC_FLUSH		0
#define VDEC_FLUSH_BS_AND_FRAME	3

/* vsi->input_driven; INPUT_DRIVEN_PUT_FRM is not implemented */
#define VDEC_INPUT_DRIVEN_CB_FRM	1
#define VDEC_INPUT_DRIVEN_PUT_FRM	2

/* bits of vsi->dec_params.dec_param_change (not enum mtk_dec_param) */
#define VDEC_WIRE_DECODE_MODE		(1 << 0)
#define VDEC_WIRE_FIXED_MAX_FRAME_SIZE	(1 << 1)
#define VDEC_WIRE_WAIT_KEY_FRAME	(1 << 4)
#define VDEC_WIRE_OPERATING_RATE	(1 << 5)

/* For GET_PARAM_DISP_FRAME_BUFFER and GET_PARAM_FREE_FRAME_BUFFER,
 * the caller does not own the returned buffer. The buffer will not be
 *                              released before vdec_if_deinit.
 * GET_PARAM_DISP_FRAME_BUFFER  : get next displayable frame buffer,
 *                              struct vdec_fb**
 * GET_PARAM_FREE_FRAME_BUFFER  : get non-referenced framebuffer, vdec_fb**
 * GET_PARAM_PIC_INFO           : get picture info, struct vdec_pic_info*
 * GET_PARAM_CROP_INFO          : get crop info, struct v4l2_crop*
 * GET_PARAM_DPB_SIZE           : get dpb size, __s32*
 * GET_PARAM_FRAME_INTERVAL     : get frame interval info*
 * GET_PARAM_ERRORMB_MAP        : get error mocroblock when decode error*
 * GET_PARAM_CAPABILITY_SUPPORTED_FORMATS: get codec supported format capability
 * GET_PARAM_CAPABILITY_FRAME_SIZES:
 *                       get codec supported frame size & alignment info
 */
enum vdec_get_param_type {
	GET_PARAM_DISP_FRAME_BUFFER,
	GET_PARAM_FREE_FRAME_BUFFER,
	GET_PARAM_FREE_BITSTREAM_BUFFER,
	GET_PARAM_PIC_INFO,
	GET_PARAM_CROP_INFO,
	GET_PARAM_DPB_SIZE,
	GET_PARAM_FRAME_INTERVAL,
	GET_PARAM_ERRORMB_MAP,
	GET_PARAM_CAPABILITY_SUPPORTED_FORMATS,
	GET_PARAM_CAPABILITY_FRAME_SIZES,
	GET_PARAM_COLOR_DESC,
	GET_PARAM_ASPECT_RATIO,
	GET_PARAM_PLATFORM_SUPPORTED_FIX_BUFFERS,
	GET_PARAM_PLATFORM_SUPPORTED_FIX_BUFFERS_SVP,
	GET_PARAM_INTERLACING,
	GET_PARAM_CODEC_TYPE,
	GET_PARAM_INPUT_DRIVEN
};

/*
 * enum vdec_set_param_type - The type of set parameter used in
 *		struct vdec_ap_ipi_set_param
 * The first block is the daemon's numbering. The second one only exists
 * inside the driver and is never sent.
 */
enum vdec_set_param_type {
	SET_PARAM_DECODE_MODE,
	SET_PARAM_SET_FIXED_MAX_OUTPUT_BUFFER,
	SET_PARAM_COMPRESSED_MODE,
	SET_PARAM_CRC_PATH,
	SET_PARAM_GOLDEN_PATH,
	SET_PARAM_FB_NUM_PLANES,
	SET_PARAM_WAIT_KEY_FRAME,
	SET_PARAM_OPERATING_RATE,
	SET_PARAM_TOTAL_BITSTREAM_BUFQ_COUNT,
	SET_PARAM_TOTAL_FRAME_BUFQ_COUNT,

	SET_PARAM_FRAME_SIZE = 0x100,
	SET_PARAM_UFO_MODE,
	SET_PARAM_NAL_SIZE_LENGTH,
	SET_PARAM_DEC_LOG,
};

#define VDEC_MSG_AP_SEND_PREFIX \
	__u32 msg_id; \
	__u32 ctx_id; \
	__u64 vcu_inst_addr

/* ap_inst_addr carries ctx->id, never a kernel pointer */
#define VDEC_MSG_PREFIX \
	__u32 msg_id; \
	__u32 ctx_id; \
	__u64 ap_inst_addr; \
	__s32 status; \
	__u32 reserved

struct vdec_ap_ipi_cmd {
	VDEC_MSG_AP_SEND_PREFIX;
	__u32 drain_type;
	__u32 reserved;
};
VCU_IPIMSG_SIZE_CHECK(vdec_ap_ipi_cmd, 24);

/* acks and daemon requests */
struct vdec_vcu_ipi_ack {
	VDEC_MSG_PREFIX;
	__s32 id;
	__u32 data;
	__u64 payload;
};
VCU_IPIMSG_SIZE_CHECK(vdec_vcu_ipi_ack, 40);
_Static_assert(offsetof(struct vdec_vcu_ipi_ack, ap_inst_addr) == 8 &&
	offsetof(struct vdec_vcu_ipi_ack, status) == 16, "vdec ack layout");

struct vdec_ap_ipi_init {
	VDEC_MSG_PREFIX;
};
VCU_IPIMSG_SIZE_CHECK(vdec_ap_ipi_init, 24);

struct vdec_vcu_ipi_init_ack {
	VDEC_MSG_PREFIX;
	__u64 vcu_inst_addr;
};
VCU_IPIMSG_SIZE_CHECK(vdec_vcu_ipi_init_ack, 32);

struct vdec_ap_ipi_dec_start {
	VDEC_MSG_AP_SEND_PREFIX;
	__u32 data[6];
};
VCU_IPIMSG_SIZE_CHECK(vdec_ap_ipi_dec_start, 40);

struct vdec_ap_ipi_set_param {
	VDEC_MSG_AP_SEND_PREFIX;
	__u32 id;
	__u32 reserved;
	__u32 data[10];
};
VCU_IPIMSG_SIZE_CHECK(vdec_ap_ipi_set_param, 64);

struct vdec_ap_ipi_query_cap {
	VDEC_MSG_PREFIX;
	__u64 ap_data_addr;	/* unused: the driver keeps the pointer */
	__u32 id;
};
VCU_IPIMSG_SIZE_CHECK(vdec_ap_ipi_query_cap, 40);

struct vdec_vcu_ipi_query_cap_ack {
	VDEC_MSG_PREFIX;
	__u64 ap_data_addr;
	__u64 vcu_data_addr;
	__u32 id;
};
VCU_IPIMSG_SIZE_CHECK(vdec_vcu_ipi_query_cap_ack, 48);

/*
 * Ring entries hold buffer ids (vb2 index + 1, 0 = none), translated back to
 * kernel pointers by the driver.
 */
struct vdec_fb_entry {
	__u64 vdec_fb_va;
	__u64 timestamp;
	__u16 field;
	__u16 frame_type;
	__u32 flags;
};

struct ring_bs_list {
	__u64 vdec_bs_va_list[DEC_MAX_BS_NUM];
	__u32 read_idx;
	__u32 write_idx;
	__u32 count;
	__u32 reserved;
};
VCU_IPIMSG_SIZE_CHECK(ring_bs_list, 528);

struct ring_fb_list {
	struct vdec_fb_entry fb_list[DEC_MAX_FB_NUM];
	__u32 read_idx;
	__u32 write_idx;
	__u32 count;
	__u32 reserved;
};
VCU_IPIMSG_SIZE_CHECK(ring_fb_list, 1552);

struct vdec_wire_dec_params {
	__u32 dec_param_change;
	__u32 decode_mode;
	__u32 fixed_max_frame_size_width;
	__u32 fixed_max_frame_size_height;
	__u32 fixed_max_frame_buffer_mode;
	__u64 crc_path;
	__u64 golden_path;
	__u32 wait_key_frame;
	__u32 svp_mode;
	__u32 operating_rate;
	__u32 decode_error_handle_mode;
	__u32 queued_frame_buf_count;
	__s32 priority;
	__s32 slice_count;
	__u32 vpeek;
	__u32 linecount_threshold_mode;
};
VCU_IPIMSG_SIZE_CHECK(vdec_wire_dec_params, 80);

struct vdec_dec_info {
	__u32 dpb_sz;
	__u32 vdec_changed_info;
	__u64 bs_dma;
	__u64 bs_fd;
	__u64 bs_non_acp_dma;
	__u64 fb_dma[VIDEO_MAX_PLANES];
	__u64 fb_fd[VIDEO_MAX_PLANES];
	__u64 vdec_bs_va;
	__u64 vdec_fb_va;
	__u32 fb_num_planes;
	__u32 index;
	__u32 error_map;
	__u32 error_code[4];
	__u64 timestamp;
};
VCU_IPIMSG_SIZE_CHECK(vdec_dec_info, 216);

struct vdec_vsi {
	struct ring_bs_list list_free_bs;
	struct ring_fb_list list_free;
	struct ring_fb_list list_disp;
	struct vdec_wire_dec_params dec_params;
	struct vdec_dec_info dec;
	struct vdec_pic_info pic;
	/* layout of struct mtk_color_desc plus one reserved word */
	struct mtk_color_desc color_desc;
	__u32 color_desc_reserved;
	struct v4l2_rect crop;
	struct v4l2_fract time_per_frame;
	__u32 aspect_ratio;
	__u32 fix_buffers;
	__u32 interlacing;
	__u32 codec_type;
	__u8 input_driven;
	__u8 output_async;
	__u8 low_pw_mode;
	__u8 in_group;
	__u8 cpu_hint;
	__s8 crc_path[256];
	__s8 golden_path[256];
	__u64 general_buf_dma;
	__s32 general_buf_fd;
	__u32 general_buf_size;
	__u64 meta_buf_dma;
	__s32 meta_buf_fd;
	__u32 meta_buf_size;
	__u32 ipi_blocked;
	__u32 interlacing_fieldseq;
	__u8 hdr10plus_buf[132];	/* struct hdr10plus_info */
	__u8 hdr10_info[40];		/* struct v4l2_vdec_hdr10_info */
	__u8 hdr10_info_valid;
	__u8 trick_mode;
	__u8 flush_type;
	__u32 ctx_id;
	__s32 op_rate;
	__s32 op_rate_adaptive;
	__s32 priority;
	__u32 codec_fmt;
	__s32 target_freq;
	__u32 is_active;
	__u8 res_info[16];		/* struct vdec_resource_info */
	__u64 bandwidth_info[4];	/* struct vdec_bandwidth_info */
};
VCU_IPIMSG_SIZE_CHECK(vdec_vsi, 4920);

#endif
