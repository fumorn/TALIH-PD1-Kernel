/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __MT6771_GPU_POWER_H__
#define __MT6771_GPU_POWER_H__

#include <linux/types.h>
#include <linux/io.h>

struct device;
struct regulator;

/**
 * Minimal MT6771 GPU power-up state for the 6.12 CI image.
 *
 * This helper bypasses the missing MT6771 scpsys/mfgcfg CCF providers:
 * it programs the five MFG MTCMOS domains and MFG_CG directly.
 * VGPU/VSRAM_GPU are obtained from the device supplies when present.
 */
struct mt6771_gpu_power {
	struct device *dev;
	void __iomem *mfg_cfg;
	void __iomem *spm;
	void __iomem *infracfg_ao;
	void __iomem *topckgen;
	struct regulator *vgpu;
	struct regulator *vsram_gpu;
	bool powered;
};

/*
 * Map the MFG/SPM/TOPCKGEN regions and look up the optional supplies.
 * Must be called from a sleepable context. Returns -EPROBE_DEFER when a
 * referenced regulator is not probed yet.
 */
int mt6771_gpu_power_init(struct mt6771_gpu_power *p, struct device *dev);

/*
 * Enable VSRAM_GPU then VGPU, put TOP_MUX_MFG on 26 MHz (diagnostic safe
 * clock), power the five MFG domains, release MFG_2D bus protection, open
 * MFG_CG and enable the timestamp register. Returns 0 on success,
 * -ETIMEDOUT if a hardware status bit never settles.
 */
int mt6771_gpu_power_on(struct mt6771_gpu_power *p);

/* Deliberately a no-op for the first bring-up: never power the GPU down. */
void mt6771_gpu_power_off(struct mt6771_gpu_power *p);

#endif /* __MT6771_GPU_POWER_H__ */
