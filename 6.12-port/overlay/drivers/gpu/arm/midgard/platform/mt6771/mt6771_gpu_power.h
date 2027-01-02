/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __MT6771_GPU_POWER_H__
#define __MT6771_GPU_POWER_H__

#include <linux/types.h>
#include <linux/io.h>

struct device;
struct regulator;
struct clk;

/**
 * Minimal MT6771 GPU power-up state for the 6.12 CI image.
 *
 * This helper bypasses the missing MT6771 scpsys/mfgcfg CCF providers:
 * it programs the five MFG MTCMOS domains and MFG_CG directly.
 * VGPU/VSRAM_GPU are obtained from the device supplies when present.
 * The GPU clock is driven through the existing topckgen CCF provider
 * (TOP_MUX_MFG / TOP_MFGPLL_CK). The OPP frequency/voltage are read from
 * the optional operating-points-v2 table on the mali device node, with a
 * 300 MHz / 900 mV fallback for DTBs that predate the table.
 */
struct mt6771_gpu_power {
	struct device *dev;
	void __iomem *mfg_cfg;
	void __iomem *spm;
	void __iomem *infracfg_ao;
	void __iomem *topckgen;
	struct regulator *vgpu;
	struct regulator *vsram_gpu;
	struct clk *mfg_pll;	/* APMIXED MFGPLL (apmixed) */
	struct clk *mfg_mux;	/* TOP_MUX_MFG (topckgen) */
	struct clk *mfg_main;	/* TOP_MFGPLL_CK (topckgen) */
	u32 target_freq_hz;
	int vgpu_uv;
	bool powered;
};

/*
 * Map the MFG/SPM/TOPCKGEN regions, look up the topckgen MFG clocks and
 * the optional supplies, and read the optional GPU OPP table.
 * Must be called from a sleepable context. Returns -EPROBE_DEFER when a
 * referenced regulator or clock provider is not probed yet.
 */
int mt6771_gpu_power_init(struct mt6771_gpu_power *p, struct device *dev);

/*
 * Set VSRAM_GPU and VGPU before enabling them, set the GPU clock to the
 * selected OPP frequency (>= 300 MHz), power the five MFG domains, release
 * MFG_2D bus protection, open MFG_CG and enable the timestamp register.
 * Returns 0 on success, -ETIMEDOUT if a hardware status bit never settles,
 * or another negative errno on clock/regulator failure.
 */
int mt6771_gpu_power_on(struct mt6771_gpu_power *p);

/* Deliberately a no-op for the first bring-up: never power the GPU down. */
void mt6771_gpu_power_off(struct mt6771_gpu_power *p);

#endif /* __MT6771_GPU_POWER_H__ */
