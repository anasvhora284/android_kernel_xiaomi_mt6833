// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2021 MediaTek Inc.
 *
 * MediaTek GPU HW counter / SWPM sampler implemented using kbase_hwcnt_virtualizer.
 */

#include <linux/hrtimer.h>
#include <linux/kref.h>
#include <linux/ktime.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/workqueue.h>

#include "mali_kbase.h"
#include "hwcnt/mali_kbase_hwcnt_gpu.h"
#include "hwcnt/mali_kbase_hwcnt_types.h"
#include "hwcnt/mali_kbase_hwcnt_virtualizer.h"
#include <uapi/gpu/arm/midgard/mali_kbase_ioctl.h>

#include <platform/mtk_mfg_counter.h>
#include "mtk_gpu_hwcnt.h"

#ifdef CONFIG_MTK_PERF_TRACKER
#include <perf_tracker_internal.h>
#endif
#if IS_ENABLED(CONFIG_MTK_SWPM)
#include <mtk_swpm_interface.h>
#include <mtk_gpu_swpm_plat.h>
#endif

#define MTK_HWCNT_MIN_U32_ENTRIES 512U

struct mtk_gpu_hwcnt_client {
	struct kref refcount;
	struct kbase_hwcnt_virtualizer *hvirt;
	struct kbase_hwcnt_virtualizer_client *hvcli;
	struct kbase_hwcnt_enable_map enable_map;
	struct kbase_hwcnt_dump_buffer dump_buf;
	u32 *u32_buf;
	size_t u32_count;
	struct hrtimer dump_timer;
	struct work_struct dump_work;
	u32 dump_interval_ns;
	size_t suspend_count;
	bool active;
};

struct mtk_gpu_perf {
	uint32_t counter[VINSTR_PERF_COUNTER_LAST];
};

static DEFINE_MUTEX(mtk_hwcnt_lock);
static struct mtk_gpu_hwcnt_client *mtk_cli;
static u32 *kernel_dump;
static int mtk_pm_tool = pm_non;

static enum hrtimer_restart mtk_hwcnt_dump_timer(struct hrtimer *timer)
{
	struct mtk_gpu_hwcnt_client *cli =
		container_of(timer, struct mtk_gpu_hwcnt_client, dump_timer);

	kbase_hwcnt_virtualizer_queue_work(cli->hvirt, &cli->dump_work);
	return HRTIMER_NORESTART;
}

static void mtk_hwcnt_arm_timer_locked(struct mtk_gpu_hwcnt_client *cli)
{
	if (!cli || !cli->active || cli->suspend_count || !cli->dump_interval_ns)
		return;

	hrtimer_start(&cli->dump_timer, ns_to_ktime(cli->dump_interval_ns),
		      HRTIMER_MODE_REL);
}

static void mtk_hwcnt_dump_worker(struct work_struct *work)
{
	struct mtk_gpu_hwcnt_client *cli =
		container_of(work, struct mtk_gpu_hwcnt_client, dump_work);
	u64 ts_start_ns = 0;
	u64 ts_end_ns = 0;
	size_t i, values;
	int err;

	mutex_lock(&mtk_hwcnt_lock);
	if (!cli->active || cli->suspend_count || !cli->hvcli)
		goto out_unlock;

	err = kbase_hwcnt_virtualizer_client_dump(cli->hvcli, &ts_start_ns,
						  &ts_end_ns, &cli->dump_buf);
	if (!err) {
		kbase_hwcnt_gpu_patch_dump_headers(&cli->dump_buf,
						   &cli->enable_map);
		kbase_hwcnt_dump_buffer_zero_non_enabled(&cli->dump_buf,
							 &cli->enable_map);

		values = cli->dump_buf.metadata->dump_buf_bytes /
			 KBASE_HWCNT_VALUE_BYTES;
		values = min(values, cli->u32_count);
		for (i = 0; i < values; i++) {
			u64 val = cli->dump_buf.dump_buf[i];

			cli->u32_buf[i] = (val > U32_MAX) ? U32_MAX : (u32)val;
		}

		kernel_dump = cli->u32_buf;
		if (mtk_pm_tool == pm_ltr)
			MTK_update_gpu_LTR();
#if IS_ENABLED(CONFIG_MTK_SWPM)
		else if (mtk_pm_tool == pm_swpm)
			MTK_update_gpu_swpm();
#endif
	}

	mtk_hwcnt_arm_timer_locked(cli);
out_unlock:
	mutex_unlock(&mtk_hwcnt_lock);
}

static void mtk_hwcnt_release_kref(struct kref *kref)
{
	struct mtk_gpu_hwcnt_client *cli =
		container_of(kref, struct mtk_gpu_hwcnt_client, refcount);

	if (cli->hvcli)
		kbase_hwcnt_virtualizer_client_destroy(cli->hvcli);
	if (cli->dump_buf.metadata)
		kbase_hwcnt_dump_buffer_free(&cli->dump_buf);
	if (cli->enable_map.metadata)
		kbase_hwcnt_enable_map_free(&cli->enable_map);
	kfree(cli->u32_buf);
	kfree(cli);
}

static void mtk_hwcnt_destroy_client(struct mtk_gpu_hwcnt_client *cli)
{
	if (!cli)
		return;

	hrtimer_cancel(&cli->dump_timer);
	cancel_work_sync(&cli->dump_work);
	kref_put(&cli->refcount, mtk_hwcnt_release_kref);
}

void MTK_update_mtk_pm(int flag)
{
	mtk_pm_tool = flag;
}

int MTK_get_mtk_pm(void)
{
	return mtk_pm_tool;
}

int MTK_kbase_vinstr_hwcnt_reader_setup(
	struct kbase_hwcnt_virtualizer *hvirt,
	struct kbase_ioctl_hwcnt_reader_setup *setup)
{
	const struct kbase_hwcnt_metadata *metadata;
	struct kbase_hwcnt_physical_enable_map phys_map = { 0 };
	struct mtk_gpu_hwcnt_client *cli;
	size_t values;
	int err;
#if IS_ENABLED(CONFIG_MTK_SWPM)
	phys_addr_t *ptr = NULL;
	struct gpu_swpm_rec_data *gpu_ptr;
#endif

	if (!hvirt || !setup || setup->buffer_count == 0)
		return -EINVAL;

	metadata = kbase_hwcnt_virtualizer_metadata(hvirt);
	if (!metadata)
		return -EINVAL;

	cli = kzalloc(sizeof(*cli), GFP_KERNEL);
	if (!cli)
		return -ENOMEM;

	kref_init(&cli->refcount);
	cli->hvirt = hvirt;
	hrtimer_init(&cli->dump_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	cli->dump_timer.function = mtk_hwcnt_dump_timer;
	INIT_WORK(&cli->dump_work, mtk_hwcnt_dump_worker);

	err = kbase_hwcnt_enable_map_alloc(metadata, &cli->enable_map);
	if (err)
		goto err_free;

	phys_map.fe_bm = setup->fe_bm;
	phys_map.shader_bm = setup->shader_bm;
	phys_map.tiler_bm = setup->tiler_bm;
	phys_map.mmu_l2_bm = setup->mmu_l2_bm;
	kbase_hwcnt_gpu_enable_map_from_physical(&cli->enable_map, &phys_map);

	err = kbase_hwcnt_dump_buffer_alloc(metadata, &cli->dump_buf);
	if (err)
		goto err_free;

	values = metadata->dump_buf_bytes / KBASE_HWCNT_VALUE_BYTES;
	cli->u32_count = max_t(size_t, values, MTK_HWCNT_MIN_U32_ENTRIES);
	cli->u32_buf = kcalloc(cli->u32_count, sizeof(u32), GFP_KERNEL);
	if (!cli->u32_buf) {
		err = -ENOMEM;
		goto err_free;
	}

	err = kbase_hwcnt_virtualizer_client_create(hvirt, &cli->enable_map,
						    &cli->hvcli);
	if (err)
		goto err_free;

	mutex_lock(&mtk_hwcnt_lock);
	if (mtk_cli) {
		struct mtk_gpu_hwcnt_client *old_cli = mtk_cli;

		mtk_cli = NULL;
		kernel_dump = NULL;
		old_cli->active = false;
		mutex_unlock(&mtk_hwcnt_lock);
		mtk_hwcnt_destroy_client(old_cli);
		mutex_lock(&mtk_hwcnt_lock);
	}

	cli->active = true;
	mtk_cli = cli;
#if IS_ENABLED(CONFIG_MTK_SWPM)
	if (mtk_pm_tool == pm_swpm) {
		swpm_mem_addr_request(GPU_SWPM_TYPE, &ptr);
		gpu_ptr = (struct gpu_swpm_rec_data *)ptr;
		if (gpu_ptr)
			gpu_ptr->gpu_enable = 1;
	}
#endif
	mutex_unlock(&mtk_hwcnt_lock);

	return 0;

err_free:
	mtk_hwcnt_destroy_client(cli);
	return err;
}

void MTK_kbasep_vinstr_hwcnt_set_interval(unsigned int interval)
{
	struct mtk_gpu_hwcnt_client *cli;

	mutex_lock(&mtk_hwcnt_lock);
	cli = mtk_cli;
	if (!cli) {
		mutex_unlock(&mtk_hwcnt_lock);
		return;
	}

	cli->dump_interval_ns = interval;
	if (interval == 0) {
		kref_get(&cli->refcount);
		mutex_unlock(&mtk_hwcnt_lock);
		hrtimer_cancel(&cli->dump_timer);
		cancel_work_sync(&cli->dump_work);
		kref_put(&cli->refcount, mtk_hwcnt_release_kref);
		return;
	}

	mtk_hwcnt_arm_timer_locked(cli);
	mutex_unlock(&mtk_hwcnt_lock);
}

void MTK_kbasep_vinstr_hwcnt_release(void)
{
	struct mtk_gpu_hwcnt_client *cli;
#if IS_ENABLED(CONFIG_MTK_SWPM)
	phys_addr_t *ptr = NULL;
	struct gpu_swpm_rec_data *gpu_ptr;
#endif

	mutex_lock(&mtk_hwcnt_lock);
	mtk_pm_tool = pm_non;
	cli = mtk_cli;
	mtk_cli = NULL;
	kernel_dump = NULL;
	if (cli)
		cli->active = false;
#if IS_ENABLED(CONFIG_MTK_SWPM)
	swpm_mem_addr_request(GPU_SWPM_TYPE, &ptr);
	gpu_ptr = (struct gpu_swpm_rec_data *)ptr;
	if (gpu_ptr) {
		gpu_ptr->gpu_enable = 0;
		MTK_reset_urate();
	}
#endif
	mutex_unlock(&mtk_hwcnt_lock);

	mtk_hwcnt_destroy_client(cli);
}

void MTK_kbase_vinstr_suspend(void)
{
	struct mtk_gpu_hwcnt_client *cli;

	mutex_lock(&mtk_hwcnt_lock);
	cli = mtk_cli;
	if (!cli) {
		mutex_unlock(&mtk_hwcnt_lock);
		return;
	}
	if (!WARN_ON(cli->suspend_count == SIZE_MAX))
		cli->suspend_count++;
	kref_get(&cli->refcount);
	mutex_unlock(&mtk_hwcnt_lock);

	hrtimer_cancel(&cli->dump_timer);
	cancel_work_sync(&cli->dump_work);
	kref_put(&cli->refcount, mtk_hwcnt_release_kref);
#if IS_ENABLED(CONFIG_MTK_SWPM)
	if (mtk_pm_tool == pm_ltr || mtk_pm_tool == pm_swpm)
		MTK_reset_urate();
#endif
}

void MTK_kbase_vinstr_resume(void)
{
	struct mtk_gpu_hwcnt_client *cli;

	mutex_lock(&mtk_hwcnt_lock);
	cli = mtk_cli;
	if (!cli) {
		mutex_unlock(&mtk_hwcnt_lock);
		return;
	}
	if (!WARN_ON(cli->suspend_count == 0))
		cli->suspend_count--;
	if (cli->suspend_count == 0)
		mtk_hwcnt_arm_timer_locked(cli);
	mutex_unlock(&mtk_hwcnt_lock);
}

#if IS_ENABLED(CONFIG_MTK_SWPM)
void MTK_reset_urate(void)
{
	phys_addr_t *ptr = NULL;
	struct gpu_swpm_rec_data *gpu_ptr;

	swpm_mem_addr_request(GPU_SWPM_TYPE, &ptr);
	gpu_ptr = (struct gpu_swpm_rec_data *)ptr;
	if (!gpu_ptr)
		return;

	gpu_ptr->gpu_counter[galu_fma_urate] = 0;
	gpu_ptr->gpu_counter[galu_cvt_urate] = 0;
	gpu_ptr->gpu_counter[galu_sfu_urate] = 0;
	gpu_ptr->gpu_counter[gtex_urate] = 0;
	gpu_ptr->gpu_counter[glsc_urate] = 0;
	gpu_ptr->gpu_counter[gl2c_urate] = 0;
	gpu_ptr->gpu_counter[gvary_urate] = 0;
	gpu_ptr->gpu_counter[gtiler_urate] = 0;
}

void MTK_update_gpu_swpm(void)
{
	unsigned int pm_gpu_loading = 0;
	unsigned int exec_active;
	unsigned int exec_instr_fma, exec_instr_cvt, exec_instr_sfu;
	unsigned int tfilt_num;
	unsigned int l2_any;
	unsigned int lsc_active;
	unsigned int vary_active;
	unsigned int tiler_active;
	unsigned int rast_active;
	phys_addr_t *ptr = NULL;
	struct gpu_swpm_rec_data *gpu_ptr;

	if (!kernel_dump)
		return;

	mtk_get_gpu_loading(&pm_gpu_loading);
	swpm_mem_addr_request(GPU_SWPM_TYPE, &ptr);
	gpu_ptr = (struct gpu_swpm_rec_data *)ptr;
	if (!gpu_ptr)
		return;

	gpu_ptr->gpu_counter[gfreq] = mt_gpufreq_get_cur_freq();
	gpu_ptr->gpu_counter[gvolt] = mt_gpufreq_get_cur_volt();
	gpu_ptr->gpu_counter[gloading] = pm_gpu_loading;
	exec_active = kernel_dump[6];
	exec_instr_fma = kernel_dump[411];
	exec_instr_cvt = kernel_dump[412];
	exec_instr_sfu = kernel_dump[413];
	tfilt_num = kernel_dump[423];
	l2_any = (kernel_dump[153] + kernel_dump[217]) / 2;
	lsc_active = kernel_dump[440] + kernel_dump[441];
	vary_active = kernel_dump[434] + kernel_dump[435];
	tiler_active = kernel_dump[68];
	rast_active = kernel_dump[459];
	if (exec_active == 0) {
		gpu_ptr->gpu_counter[galu_fma_urate] = 0;
		gpu_ptr->gpu_counter[galu_cvt_urate] = 0;
		gpu_ptr->gpu_counter[galu_sfu_urate] = 0;
		gpu_ptr->gpu_counter[gtex_urate] = 0;
		gpu_ptr->gpu_counter[glsc_urate] = 0;
		gpu_ptr->gpu_counter[gl2c_urate] = 0;
		gpu_ptr->gpu_counter[gvary_urate] = 0;
		gpu_ptr->gpu_counter[gtiler_urate] = 0;
		gpu_ptr->gpu_counter[grast_urate] = 0;
	} else {
		gpu_ptr->gpu_counter[galu_fma_urate] = exec_instr_fma * 100 / exec_active;
		gpu_ptr->gpu_counter[galu_cvt_urate] = exec_instr_cvt * 100 / exec_active;
		gpu_ptr->gpu_counter[galu_sfu_urate] = exec_instr_sfu * 100 / exec_active;
		gpu_ptr->gpu_counter[gtex_urate] = tfilt_num * 100 / exec_active;
		gpu_ptr->gpu_counter[glsc_urate] = lsc_active * 100 / exec_active;
		gpu_ptr->gpu_counter[gl2c_urate] = l2_any * 100 / exec_active;
		gpu_ptr->gpu_counter[gvary_urate] = vary_active * 100 / exec_active;
		gpu_ptr->gpu_counter[gtiler_urate] = tiler_active * 100 / exec_active;
		gpu_ptr->gpu_counter[grast_urate] = rast_active * 100 / exec_active;
	}
}
#endif

void MTK_update_gpu_LTR(void)
{
	unsigned int pm_gpu_loading = 0;
	struct mtk_gpu_perf gpu_perf_counter;
	unsigned int stall_counter[4] = { 0 };

	if (!kernel_dump)
		return;

	mtk_get_gpu_loading(&pm_gpu_loading);
	gpu_perf_counter.counter[VINSTR_GPU_FREQ] = mt_gpufreq_get_cur_freq();
	gpu_perf_counter.counter[VINSTR_GPU_VOLT] = mt_gpufreq_get_cur_volt();
	gpu_perf_counter.counter[VINSTR_GPU_LOADING] = pm_gpu_loading;
#if IS_ENABLED(CONFIG_MACH_MT6853) || IS_ENABLED(CONFIG_MACH_MT6833) || IS_ENABLED(CONFIG_MACH_MT6781)
	gpu_perf_counter.counter[VINSTR_GPU_ACTIVE] = kernel_dump[6];
	gpu_perf_counter.counter[VINSTR_EXEC_INSTR_FMA] = kernel_dump[219];
	gpu_perf_counter.counter[VINSTR_EXEC_INSTR_CVT] = kernel_dump[220];
	gpu_perf_counter.counter[VINSTR_EXEC_INSTR_SFU] = kernel_dump[221];
	gpu_perf_counter.counter[VINSTR_EXEC_INSTR_MSG] = kernel_dump[222];
	gpu_perf_counter.counter[VINSTR_EXEC_CORE_ACTIVE] = kernel_dump[218];
	gpu_perf_counter.counter[VINSTR_FRAG_ACTIVE] = kernel_dump[196];
	gpu_perf_counter.counter[VINSTR_TILER_ACTIVE] = kernel_dump[68];
	gpu_perf_counter.counter[VINSTR_VARY_SLOT_32] = kernel_dump[242];
	gpu_perf_counter.counter[VINSTR_VARY_SLOT_16] = kernel_dump[243];
	gpu_perf_counter.counter[VINSTR_TEX_FILT_NUM_OPERATIONS] = kernel_dump[231];
	gpu_perf_counter.counter[VINSTR_LS_MEM_READ_FULL] = kernel_dump[236];
	gpu_perf_counter.counter[VINSTR_LS_MEM_WRITE_FULL] = kernel_dump[238];
	gpu_perf_counter.counter[VINSTR_LS_MEM_READ_SHORT] = kernel_dump[237];
	gpu_perf_counter.counter[VINSTR_LS_MEM_WRITE_SHORT] = kernel_dump[239];
	gpu_perf_counter.counter[VINSTR_L2_EXT_WRITE_BEATS] = kernel_dump[175];
	gpu_perf_counter.counter[VINSTR_L2_EXT_READ_BEATS] = kernel_dump[160];
	gpu_perf_counter.counter[VINSTR_L2_EXT_RRESP_0_127] = kernel_dump[165];
	gpu_perf_counter.counter[VINSTR_L2_EXT_RRESP_128_191] = kernel_dump[166];
	gpu_perf_counter.counter[VINSTR_L2_EXT_RRESP_192_255] = kernel_dump[167];
	gpu_perf_counter.counter[VINSTR_L2_EXT_RRESP_256_319] = kernel_dump[168];
	gpu_perf_counter.counter[VINSTR_L2_EXT_RRESP_320_383] = kernel_dump[169];
	gpu_perf_counter.counter[VINSTR_L2_ANY_LOOKUP] = kernel_dump[153];
	gpu_perf_counter.counter[VINSTR_JS0_ACTIVE] = kernel_dump[10];
	gpu_perf_counter.counter[VINSTR_JS1_ACTIVE] = kernel_dump[18];
#else
	gpu_perf_counter.counter[VINSTR_GPU_ACTIVE] = kernel_dump[6];
	gpu_perf_counter.counter[VINSTR_EXEC_INSTR_FMA] = kernel_dump[411];
	gpu_perf_counter.counter[VINSTR_EXEC_INSTR_CVT] = kernel_dump[412];
	gpu_perf_counter.counter[VINSTR_EXEC_INSTR_SFU] = kernel_dump[413];
	gpu_perf_counter.counter[VINSTR_EXEC_INSTR_MSG] = kernel_dump[414];
	gpu_perf_counter.counter[VINSTR_EXEC_CORE_ACTIVE] = kernel_dump[410];
	gpu_perf_counter.counter[VINSTR_FRAG_ACTIVE] = kernel_dump[388];
	gpu_perf_counter.counter[VINSTR_TILER_ACTIVE] = kernel_dump[68];
	gpu_perf_counter.counter[VINSTR_VARY_SLOT_32] = kernel_dump[434];
	gpu_perf_counter.counter[VINSTR_VARY_SLOT_16] = kernel_dump[435];
	gpu_perf_counter.counter[VINSTR_TEX_FILT_NUM_OPERATIONS] = kernel_dump[423];
	gpu_perf_counter.counter[VINSTR_LS_MEM_READ_FULL] = kernel_dump[428];
	gpu_perf_counter.counter[VINSTR_LS_MEM_WRITE_FULL] = kernel_dump[430];
	gpu_perf_counter.counter[VINSTR_LS_MEM_READ_SHORT] = kernel_dump[429];
	gpu_perf_counter.counter[VINSTR_LS_MEM_WRITE_SHORT] = kernel_dump[431];
	gpu_perf_counter.counter[VINSTR_L2_EXT_WRITE_BEATS] = kernel_dump[175] + kernel_dump[239];
	gpu_perf_counter.counter[VINSTR_L2_EXT_READ_BEATS] = kernel_dump[160] + kernel_dump[224];
	gpu_perf_counter.counter[VINSTR_L2_EXT_RRESP_0_127] = kernel_dump[165] + kernel_dump[229];
	gpu_perf_counter.counter[VINSTR_L2_EXT_RRESP_128_191] = kernel_dump[166] + kernel_dump[230];
	gpu_perf_counter.counter[VINSTR_L2_EXT_RRESP_192_255] = kernel_dump[167] + kernel_dump[231];
	gpu_perf_counter.counter[VINSTR_L2_EXT_RRESP_256_319] = kernel_dump[168] + kernel_dump[232];
	gpu_perf_counter.counter[VINSTR_L2_EXT_RRESP_320_383] = kernel_dump[169] + kernel_dump[233];
#if IS_ENABLED(CONFIG_MACH_MT6877)
	gpu_perf_counter.counter[VINSTR_L2_ANY_LOOKUP] = kernel_dump[153] + kernel_dump[217];
#else
	gpu_perf_counter.counter[VINSTR_L2_ANY_LOOKUP] =
		kernel_dump[153] + kernel_dump[217] + kernel_dump[281] + kernel_dump[345];
#endif
	gpu_perf_counter.counter[VINSTR_JS0_ACTIVE] = kernel_dump[10];
	gpu_perf_counter.counter[VINSTR_JS1_ACTIVE] = kernel_dump[18];
#endif
	mtk_GPU_STALL_RAW(stall_counter, 4);
	gpu_perf_counter.counter[VINSTR_STALL0] = stall_counter[0];
	gpu_perf_counter.counter[VINSTR_STALL1] = stall_counter[1];
	gpu_perf_counter.counter[VINSTR_STALL2] = stall_counter[2];
	gpu_perf_counter.counter[VINSTR_STALL3] = stall_counter[3];
#if IS_ENABLED(CONFIG_MTK_PERF_TRACKER) && IS_ENABLED(CONFIG_MTK_GPU_SWPM_SUPPORT)
	perf_update_gpu_counter(gpu_perf_counter.counter, VINSTR_PERF_COUNTER_LAST);
#endif
}
