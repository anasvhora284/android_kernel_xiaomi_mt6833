/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2021 MediaTek Inc.
 *
 * MediaTek GPU HW counter / SWPM sampler on top of kbase_hwcnt_virtualizer.
 */

#ifndef __MTK_GPU_HWCNT_H__
#define __MTK_GPU_HWCNT_H__

struct kbase_hwcnt_virtualizer;
struct kbase_ioctl_hwcnt_reader_setup;

/* MTK COUNTER indices matching perf_tracker / SSPM expectations */
typedef enum {
	VINSTR_GPU_FREQ,
	VINSTR_GPU_VOLT,
	VINSTR_GPU_LOADING,
	VINSTR_GPU_ACTIVE,
	VINSTR_EXEC_INSTR_FMA,
	VINSTR_EXEC_INSTR_CVT,
	VINSTR_EXEC_INSTR_SFU,
	VINSTR_EXEC_INSTR_MSG,
	VINSTR_EXEC_CORE_ACTIVE,
	VINSTR_FRAG_ACTIVE,
	VINSTR_TILER_ACTIVE,
	VINSTR_VARY_SLOT_32,
	VINSTR_VARY_SLOT_16,
	VINSTR_TEX_FILT_NUM_OPERATIONS,
	VINSTR_LS_MEM_READ_FULL,
	VINSTR_LS_MEM_WRITE_FULL,
	VINSTR_LS_MEM_READ_SHORT,
	VINSTR_LS_MEM_WRITE_SHORT,
	VINSTR_L2_EXT_WRITE_BEATS,
	VINSTR_L2_EXT_READ_BEATS,
	VINSTR_L2_EXT_RRESP_0_127,
	VINSTR_L2_EXT_RRESP_128_191,
	VINSTR_L2_EXT_RRESP_192_255,
	VINSTR_L2_EXT_RRESP_256_319,
	VINSTR_L2_EXT_RRESP_320_383,
	VINSTR_L2_ANY_LOOKUP,
	VINSTR_JS0_ACTIVE,
	VINSTR_JS1_ACTIVE,
	VINSTR_STALL0,
	VINSTR_STALL1,
	VINSTR_STALL2,
	VINSTR_STALL3,
	VINSTR_PERF_COUNTER_LAST
} mtk_vinstr_perf_counter;

typedef enum {
	pm_non,
	pm_ltr,
	pm_swpm,
	pm_met
} mtk_pm_tool_used;

int MTK_kbase_vinstr_hwcnt_reader_setup(
	struct kbase_hwcnt_virtualizer *hvirt,
	struct kbase_ioctl_hwcnt_reader_setup *setup);
void MTK_update_mtk_pm(int flag);
int MTK_get_mtk_pm(void);
void MTK_kbasep_vinstr_hwcnt_set_interval(unsigned int interval);
void MTK_kbasep_vinstr_hwcnt_release(void);
void MTK_kbase_vinstr_suspend(void);
void MTK_kbase_vinstr_resume(void);
#if IS_ENABLED(CONFIG_MTK_SWPM)
void MTK_reset_urate(void);
void MTK_update_gpu_swpm(void);
#endif
void MTK_update_gpu_LTR(void);

#endif /* __MTK_GPU_HWCNT_H__ */
