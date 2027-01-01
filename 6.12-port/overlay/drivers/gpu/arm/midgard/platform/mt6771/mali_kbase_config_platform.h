#ifndef _KBASE_CONFIG_PLATFORM_H_
#define _KBASE_CONFIG_PLATFORM_H_
#define GPU_FREQ_KHZ_MAX 900000
#define GPU_FREQ_KHZ_MIN 640000
#define CPU_SPEED_FUNC (NULL)
#define GPU_SPEED_FUNC (NULL)
#define POWER_MANAGEMENT_CALLBACKS (&pm_callbacks)
#define PLATFORM_FUNCS (NULL)
extern struct kbase_pm_callback_conf pm_callbacks;
#endif
