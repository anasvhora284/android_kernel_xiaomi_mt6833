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

#ifndef _VDEC_VCU_IF_H_
#define _VDEC_VCU_IF_H_

#include <linux/dma-buf.h>
#include <linux/list.h>
#include "mtk_vcu.h"
#include "vdec_ipi_msg.h"

/**
 * struct vdec_vcu_inst - VCU instance for video codec
 * @id          : ipi id for each decoder
 * @vsi         : driver structure allocated by VCU side and shared to AP side
 *                for control and info share
 * @failure     : VCU execution result status, 0: success, others: fail
 * @inst_addr   : VCU decoder instance address
 * @signaled    : 1 - Host has received ack message from VCU, 0 - not received
 * @ctx         : context for v4l2 layer integration
 * @dev         : platform device of VCU
 * @wq          : wait queue to wait VCU message ack
 * @handler     : ipi handler for each decoder
 * @abort       : abort when vpud crashed stop this instance ipi_msg
 * @list        : link into mtk_vcodec_dev.vcu_list for safe msg_ctx_id lookup
 * @query_out   : caller buffer for in-flight QUERY_CAP ack
 * @query_id    : capability ID for in-flight QUERY_CAP ack
 */
struct vdec_vcu_inst {
	enum ipi_id id;
	void *vsi;
	int32_t failure;
	u64 inst_addr;
	unsigned int signaled;
	struct mtk_vcodec_ctx *ctx;
	struct platform_device *dev;
	wait_queue_head_t wq;
	ipi_handler_t handler;
	bool abort;
	int daemon_pid;
	struct mutex *ctx_ipi_binding;
	struct list_head list;
	void *query_out;
	unsigned int query_id;
};

int vcu_dec_init(struct vdec_vcu_inst *vcu);
int vcu_dec_start(struct vdec_vcu_inst *vcu,
	uint32_t *data, unsigned int len,
	struct mtk_vcodec_mem *bs, struct vdec_fb *fb);
int vcu_dec_deinit(struct vdec_vcu_inst *vcu);
int vcu_dec_reset(struct vdec_vcu_inst *vcu, enum vdec_reset_type drain_type);
int vcu_dec_ipi_handler(void *data, unsigned int len, void *priv);
int vcu_dec_query_cap(struct vdec_vcu_inst *vcu, unsigned int id, void *out);
int vcu_dec_set_param(struct vdec_vcu_inst *vcu, unsigned int id,
	void *param, unsigned int size);
int vcu_dec_set_frame_buffer(struct vdec_vcu_inst *vcu, void *fb);

#endif
