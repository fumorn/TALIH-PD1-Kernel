#include <linux/platform_device.h>
#include <linux/module.h>
#include <mali_kbase.h>
#include <mali_kbase_defs.h>
#include <mali_kbase_config.h>
#include "mali_kbase_config_platform.h"
#include "platform/mtk_platform_common.h"
#include "mt6771_gpu_power.h"

int kbase_platform_early_init(void);

static struct mt6771_gpu_power g_gpu_power;

static int pm_callback_power_on(struct kbase_device *kbdev)
{
	int ret;

	if (!g_gpu_power.dev)
		return 0;
	if (g_gpu_power.powered)
		return 0;

	ret = mt6771_gpu_power_on(&g_gpu_power);
	if (ret) {
		dev_err(kbdev->dev, "mt6771-gpu: power_on failed: %d\n", ret);
		return ret;
	}
	return 1;
}

static void pm_callback_power_off(struct kbase_device *kbdev)
{
	mt6771_gpu_power_off(&g_gpu_power);
}

static void pm_callback_power_suspend(struct kbase_device *kbdev) { }
static void pm_callback_power_resume(struct kbase_device *kbdev) { }

struct kbase_pm_callback_conf pm_callbacks = {
	.power_on_callback = pm_callback_power_on,
	.power_off_callback = pm_callback_power_off,
	.power_suspend_callback = pm_callback_power_suspend,
	.power_resume_callback = pm_callback_power_resume,
};

static struct kbase_platform_config mtk_platform_config = { };

struct kbase_platform_config *kbase_get_platform_config(void)
{
	return &mtk_platform_config;
}

int kbase_platform_early_init(void) { return 0; }

int mtk_common_init(struct platform_device *pdev, struct kbase_device *kbdev) { return 0; }
int mtk_common_deinit(struct platform_device *pdev, struct kbase_device *kbdev) { return 0; }

int mtk_platform_init(struct platform_device *pdev, struct kbase_device *kbdev)
{
	int ret;

	ret = mt6771_gpu_power_init(&g_gpu_power, &pdev->dev);
	if (ret)
		return ret;
	return mt6771_gpu_power_on(&g_gpu_power);
}

void proc_mali_register(void) { }
void proc_mali_unregister(void) { }
int mtk_get_vgpu_power_on_flag(void) { return g_gpu_power.powered; }
int mtk_set_vgpu_power_on_flag(int power_on_id) { return 0; }
int mtk_set_mt_gpufreq_target(int freq_id) { return 0; }
unsigned long mtk_get_ged_dvfs_last_commit_idx(void) { return 0; }
void mtk_trigger_aee_report(const char *msg) { }
void mtk_trigger_emi_report(u64 pa) { }
int mtk_kbase_gpu_debug_log(void) { return 0; }
int mtk_kbase_is_gpu_always_on(void) { return 0; }
void mtk_kbase_gpu_memory_debug_init(void) { }
void mtk_kbase_gpu_memory_debug_remove(void) { }
void mtk_kbase_reset_gpu_meminfo(void) { }
void mtk_kbase_set_gpu_meminfo(ssize_t index, int pid, int used_pages) { }
bool mtk_kbase_dump_gpu_memory_usage(void) { return false; }
unsigned int mtk_kbase_report_gpu_memory_usage(void) { return 0; }
