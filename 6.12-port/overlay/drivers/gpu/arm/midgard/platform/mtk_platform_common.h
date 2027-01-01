#ifndef __MTK_PLATFORM_COMMON_H__
#define __MTK_PLATFORM_COMMON_H__
#include <linux/types.h>
#include <linux/platform_device.h>
struct kbase_device;
int mtk_common_init(struct platform_device *pdev, struct kbase_device *kbdev);
int mtk_common_deinit(struct platform_device *pdev, struct kbase_device *kbdev);
int mtk_platform_init(struct platform_device *pdev, struct kbase_device *kbdev);
void proc_mali_register(void);
void proc_mali_unregister(void);
int mtk_get_vgpu_power_on_flag(void);
int mtk_set_vgpu_power_on_flag(int power_on_id);
int mtk_set_mt_gpufreq_target(int freq_id);
unsigned long mtk_get_ged_dvfs_last_commit_idx(void);
void mtk_trigger_aee_report(const char *msg);
void mtk_trigger_emi_report(u64 pa);
int mtk_kbase_gpu_debug_log(void);
int mtk_kbase_is_gpu_always_on(void);
void mtk_kbase_gpu_memory_debug_init(void);
void mtk_kbase_gpu_memory_debug_remove(void);
void mtk_kbase_reset_gpu_meminfo(void);
void mtk_kbase_set_gpu_meminfo(ssize_t index, int pid, int used_pages);
bool mtk_kbase_dump_gpu_memory_usage(void);
unsigned int mtk_kbase_report_gpu_memory_usage(void);
#endif
