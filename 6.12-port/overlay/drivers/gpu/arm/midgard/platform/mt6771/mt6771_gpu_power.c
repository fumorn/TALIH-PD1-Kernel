// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal MT6771 GPU power-up for the CI image built from
 * upstream v6.12.123 + 6.12-port/overlay. That image has the slim
 * clk-mt6771 (topckgen/apmixed) but no clk-mt6771-pg.c and no mfgcfg
 * clock provider, so no MTK framework powers the MFG domains or opens
 * the MFG_CG gate. This helper does those writes directly.
 *
 * The GPU root mux (TOP_MUX_MFG) and its MFGPLL parent come from the
 * existing topckgen/apmixed CCF providers. The OPP table on the mali
 * device node is optional; old DTBs without it fall back to 300 MHz /
 * 900 mV.
 */
#include <linux/bits.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/kconfig.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/pm_opp.h>
#include <linux/regulator/consumer.h>
#include <dt-bindings/clock/mt6771-clk.h>

#include "mt6771_gpu_regs.h"
#include "mt6771_gpu_power.h"

#define MT6771_POLL_TRIES	1000

/* Stock 4.14 gpufreq values: VGPU_MAX_VOLT=90000, VSRAM_GPU_MAX_VOLT=100000 */
#define MT6771_GPU_MIN_FREQ_HZ	300000000UL
#define MT6771_GPU_VGPU_UV	900000
#define MT6771_GPU_VSRAM_UV	1000000
#define MT6771_GPU_VOLT_TOL_UV	125

struct mt6771_mfg_domain {
	const char *name;
	u32 con;
	u32 status;
	bool has_sram;
};

static const struct mt6771_mfg_domain mt6771_mfg_domains[] = {
	{ "mfg_async", MT6771_SPM_MFG_ASYNC_PWR_CON, MT6771_MFG_ASYNC_PWR_STA, false },
	{ "mfg",       MT6771_SPM_MFG_PWR_CON,       MT6771_MFG_PWR_STA,       true  },
	{ "mfg_core0", MT6771_SPM_MFG_CORE0_PWR_CON, MT6771_MFG_CORE0_PWR_STA, true  },
	{ "mfg_core1", MT6771_SPM_MFG_CORE1_PWR_CON, MT6771_MFG_CORE1_PWR_STA, true  },
	{ "mfg_2d",    MT6771_SPM_MFG_2D_PWR_CON,    MT6771_MFG_2D_PWR_STA,    true  },
};

static int mt6771_wait_pwr_status(struct mt6771_gpu_power *p, u32 mask, bool on)
{
	int i;

	for (i = 0; i < MT6771_POLL_TRIES; i++) {
		u32 a = readl(p->spm + MT6771_SPM_PWR_STATUS);
		u32 b = readl(p->spm + MT6771_SPM_PWR_STATUS_2ND);

		if (on && ((a & mask) == mask) && ((b & mask) == mask))
			return 0;
		if (!on && !(a & mask) && !(b & mask))
			return 0;
		usleep_range(50, 100);
	}

	dev_err(p->dev, "mt6771-gpu: PWR_STATUS timeout mask=0x%08x on=%d status=0x%08x/0x%08x\n",
		mask, on, readl(p->spm + MT6771_SPM_PWR_STATUS),
		readl(p->spm + MT6771_SPM_PWR_STATUS_2ND));
	return -ETIMEDOUT;
}

static int mt6771_wait_bit(struct mt6771_gpu_power *p, u32 reg, u32 mask,
			   bool set)
{
	int i;

	for (i = 0; i < MT6771_POLL_TRIES; i++) {
		u32 v = readl(p->spm + reg);

		if (set ? (v & mask) : !(v & mask))
			return 0;
		usleep_range(50, 100);
	}

	dev_err(p->dev, "mt6771-gpu: reg 0x%03x bit 0x%08x did not become %d\n",
		reg, mask, set);
	return -ETIMEDOUT;
}

static int mt6771_domain_power_on(struct mt6771_gpu_power *p,
				  const struct mt6771_mfg_domain *d)
{
	u32 a, b;
	int ret;

	a = readl(p->spm + MT6771_SPM_PWR_STATUS);
	b = readl(p->spm + MT6771_SPM_PWR_STATUS_2ND);

	if ((a & d->status) && (b & d->status)) {
		/*
		 * The domain may already be powered by LK, but its clock,
		 * isolation and reset controls can still be asserted. Always
		 * run the release sequence below, exactly like the 4.14
		 * spm_mtcmos_ctrl_mfg*() ON path.
		 */
		dev_info(p->dev, "mt6771-gpu: %s already on, releasing\n",
			 d->name);
	} else {
		/* Ask MTCMOS to power the domain. */
		writel(readl(p->spm + d->con) | MT6771_PWR_ON |
		       MT6771_PWR_ON_2ND, p->spm + d->con);
		ret = mt6771_wait_pwr_status(p, d->status, true);
		if (ret) {
			dev_err(p->dev, "mt6771-gpu: %s failed to power up\n",
				d->name);
			return ret;
		}
	}

	/* Release reset, isolation and clock gate, matching 4.14 ordering. */
	writel(readl(p->spm + d->con) & ~MT6771_PWR_CLK_DIS, p->spm + d->con);
	writel(readl(p->spm + d->con) & ~MT6771_PWR_ISO, p->spm + d->con);
	writel(readl(p->spm + d->con) | MT6771_PWR_RST_B, p->spm + d->con);

	if (d->has_sram) {
		writel(readl(p->spm + d->con) & ~MT6771_PWR_SRAM_PDN,
		       p->spm + d->con);
		if (mt6771_wait_bit(p, d->con, MT6771_PWR_SRAM_PDN_ACK, false)) {
			dev_err(p->dev, "mt6771-gpu: %s SRAM PDN ack timeout\n",
				d->name);
			return -ETIMEDOUT;
		}
	}

	dev_info(p->dev, "mt6771-gpu: %s powered on\n", d->name);
	return 0;
}

static int mt6771_regulator_get(struct device *dev, const char *name,
				struct regulator **out)
{
	struct regulator *r;
	int err;

	r = devm_regulator_get_optional(dev, name);
	if (IS_ERR(r)) {
		err = PTR_ERR(r);
		*out = NULL;
		if (err == -ENODEV) {
			dev_warn(dev, "mt6771-gpu: no %s-supply; relying on regulator-always-on\n", name);
			return 0;
		}
		return err;
	}
	if (!r) {
		*out = NULL;
		dev_warn(dev, "mt6771-gpu: empty %s-supply; relying on regulator-always-on\n", name);
		return 0;
	}
	*out = r;
	return 0;
}

static int mt6771_regulator_set_voltage(struct device *dev,
					struct regulator *r,
					const char *name, int uv)
{
	int ret, now;

	if (!r)
		return 0;

	ret = regulator_set_voltage(r, uv, uv + MT6771_GPU_VOLT_TOL_UV);
	if (ret) {
		dev_err(dev, "mt6771-gpu: set %s to %d mV failed: %d\n",
			name, uv / 1000, ret);
		return ret;
	}

	now = regulator_get_voltage(r);
	if (now > 0)
		dev_info(dev, "mt6771-gpu: %s %d mV (requested %d mV)\n",
			 name, now / 1000, uv / 1000);
	else
		dev_warn(dev, "mt6771-gpu: %s voltage readback failed: %d\n",
			 name, now);
	return 0;
}

static void __iomem *mt6771_map_compat(struct device *dev, const char *compat,
				     int index, const char *what)
{
	struct device_node *np;
	void __iomem *base;

	np = of_find_compatible_node(NULL, NULL, compat);
	if (!np) {
		dev_err(dev, "mt6771-gpu: missing %s node (%s)\n", what, compat);
		return NULL;
	}
	base = of_iomap(np, index);
	of_node_put(np);
	if (!base)
		dev_err(dev, "mt6771-gpu: cannot map %s reg[%d]\n", what, index);
	return base;
}

static struct clk *mt6771_get_clk(struct device *dev, const char *compat,
				  int id, const char *what)
{
	struct device_node *np;
	struct of_phandle_args clkspec;
	struct clk *clk;

	np = of_find_compatible_node(NULL, NULL, compat);
	if (!np) {
		dev_err(dev, "mt6771-gpu: missing %s node (%s)\n", what, compat);
		return ERR_PTR(-ENODEV);
	}

	/*
	 * The provider node is not a consumer, so of_clk_get() cannot be used
	 * here: it parses the node's own "clocks" property. Build a provider
	 * specifier from the provider's #clock-cells ID instead.
	 */
	memset(&clkspec, 0, sizeof(clkspec));
	clkspec.np = np;
	clkspec.args_count = 1;
	clkspec.args[0] = id;
	clk = of_clk_get_from_provider(&clkspec);
	of_node_put(np);
	if (IS_ERR(clk))
		dev_err(dev, "mt6771-gpu: cannot get %s clock: %ld\n",
			what, PTR_ERR(clk));
	return clk;
}

static u32 mt6771_gpu_parse_opp(struct device *dev, int *vgpu_uv)
{
	u32 freq_hz = (u32)MT6771_GPU_MIN_FREQ_HZ;
	int uv = MT6771_GPU_VGPU_UV;

#if IS_ENABLED(CONFIG_PM_OPP)
	if (of_find_property(dev->of_node, "operating-points-v2", NULL)) {
		struct dev_pm_opp *opp;
		unsigned long freq = MT6771_GPU_MIN_FREQ_HZ;
		int ret;

		ret = dev_pm_opp_of_add_table(dev);
		if (ret && ret != -EEXIST)
			dev_warn(dev, "mt6771-gpu: failed to add OPP table: %d\n",
				 ret);

		opp = dev_pm_opp_find_freq_ceil(dev, &freq);
		if (!IS_ERR(opp)) {
			unsigned long f = dev_pm_opp_get_freq(opp);
			unsigned long v = dev_pm_opp_get_voltage(opp);

			if (f >= MT6771_GPU_MIN_FREQ_HZ)
				freq_hz = (u32)f;
			if (v > 0 && v <= 1293750)
				uv = (int)v;
			dev_pm_opp_put(opp);
			dev_info(dev, "mt6771-gpu: OPP %u Hz, vgpu %d uV\n",
				 freq_hz, uv);
		} else {
			dev_warn(dev, "mt6771-gpu: no OPP >= %lu Hz; using %u Hz\n",
				 (unsigned long)MT6771_GPU_MIN_FREQ_HZ,
				 freq_hz);
		}
	} else {
		dev_info(dev, "mt6771-gpu: no operating-points-v2; using %u Hz / %d uV\n",
			 freq_hz, uv);
	}
#else
	dev_info(dev, "mt6771-gpu: CONFIG_PM_OPP disabled; using %u Hz / %d uV\n",
		 freq_hz, uv);
#endif
	*vgpu_uv = uv;
	return freq_hz;
}

int mt6771_gpu_power_init(struct mt6771_gpu_power *p, struct device *dev)
{
	int err;
	int vgpu_uv;

	memset(p, 0, sizeof(*p));
	p->dev = dev;
	p->target_freq_hz = (u32)MT6771_GPU_MIN_FREQ_HZ;
	p->vgpu_uv = MT6771_GPU_VGPU_UV;

	p->infracfg_ao = mt6771_map_compat(dev, "mediatek,scpsys", 0, "scpsys/infracfg");
	p->spm = mt6771_map_compat(dev, "mediatek,scpsys", 1, "scpsys/spm");
	p->mfg_cfg = mt6771_map_compat(dev, "mediatek,mfgcfg", 0, "mfgcfg");
	if (!p->infracfg_ao || !p->spm || !p->mfg_cfg)
		return -ENODEV;

	p->topckgen = mt6771_map_compat(dev, "mediatek,topckgen", 0, "topckgen");
	if (!p->topckgen)
		return -ENODEV;

	p->mfg_pll = mt6771_get_clk(dev, "mediatek,apmixed",
				    APMIXED_MFGPLL, "MFGPLL");
	if (IS_ERR(p->mfg_pll))
		return PTR_ERR(p->mfg_pll);

	p->mfg_main = mt6771_get_clk(dev, "mediatek,topckgen",
				     TOP_MFGPLL_CK, "TOP_MFGPLL_CK");
	if (IS_ERR(p->mfg_main))
		return PTR_ERR(p->mfg_main);

	p->mfg_mux = mt6771_get_clk(dev, "mediatek,topckgen",
				    TOP_MUX_MFG, "TOP_MUX_MFG");
	if (IS_ERR(p->mfg_mux))
		return PTR_ERR(p->mfg_mux);

	err = mt6771_regulator_get(dev, "vsram_gpu", &p->vsram_gpu);
	if (err)
		return err;
	err = mt6771_regulator_get(dev, "vgpu", &p->vgpu);
	if (err)
		return err;

	p->target_freq_hz = mt6771_gpu_parse_opp(dev, &vgpu_uv);
	p->vgpu_uv = vgpu_uv;
	return 0;
}

static int mt6771_clock_set_freq(struct mt6771_gpu_power *p, u32 hz)
{
	unsigned long rate;
	int ret;

	if (!p->mfg_pll || !p->mfg_main || !p->mfg_mux)
		return -ENODEV;

	/* Enable the MFGPLL chain before programming its rate. */
	ret = clk_prepare_enable(p->mfg_pll);
	if (ret) {
		dev_err(p->dev, "mt6771-gpu: enable MFGPLL failed: %d\n", ret);
		return ret;
	}

	ret = clk_set_rate(p->mfg_pll, hz);
	if (ret) {
		dev_err(p->dev, "mt6771-gpu: set MFGPLL to %u Hz failed: %d\n",
			hz, ret);
		return ret;
	}

	rate = clk_get_rate(p->mfg_pll);
	if (rate + 1000 < hz) {
		dev_err(p->dev, "mt6771-gpu: MFGPLL is %lu Hz, below %u Hz\n",
			rate, hz);
		return -EINVAL;
	}

	/* Prepare the fixed-factor parent used by TOP_MUX_MFG. */
	ret = clk_prepare_enable(p->mfg_main);
	if (ret) {
		dev_err(p->dev, "mt6771-gpu: enable TOP_MFGPLL_CK failed: %d\n",
			ret);
		return ret;
	}

	/* Open the root mux gate, then switch it to MFGPLL. */
	ret = clk_prepare_enable(p->mfg_mux);
	if (ret) {
		dev_err(p->dev, "mt6771-gpu: enable TOP_MUX_MFG failed: %d\n",
			ret);
		return ret;
	}

	ret = clk_set_parent(p->mfg_mux, p->mfg_main);
	if (ret) {
		dev_err(p->dev, "mt6771-gpu: set TOP_MUX_MFG parent failed: %d\n",
			ret);
		return ret;
	}

	rate = clk_get_rate(p->mfg_mux);
	if (rate + 1000 < hz) {
		dev_err(p->dev, "mt6771-gpu: TOP_MUX_MFG is %lu Hz, below %u Hz\n",
			rate, hz);
		return -EINVAL;
	}

	dev_info(p->dev, "mt6771-gpu: MFG clock %lu Hz (mfgpll)\n", rate);
	return 0;
}

int mt6771_gpu_power_on(struct mt6771_gpu_power *p)
{
	int ret, i;

	if (p->powered)
		return 0;

	/* Rails first, in the 4.14 order: VSRAM_GPU then VGPU. */
	ret = mt6771_regulator_set_voltage(p->dev, p->vsram_gpu, "vsram_gpu",
					   MT6771_GPU_VSRAM_UV);
	if (ret)
		return ret;
	ret = mt6771_regulator_set_voltage(p->dev, p->vgpu, "vgpu",
					   p->vgpu_uv);
	if (ret)
		return ret;

	if (p->vsram_gpu && !regulator_is_enabled(p->vsram_gpu)) {
		ret = regulator_enable(p->vsram_gpu);
		if (ret) {
			dev_err(p->dev, "mt6771-gpu: enable vsram_gpu failed: %d\n", ret);
			return ret;
		}
	}
	if (p->vgpu && !regulator_is_enabled(p->vgpu)) {
		ret = regulator_enable(p->vgpu);
		if (ret) {
			dev_err(p->dev, "mt6771-gpu: enable vgpu failed: %d\n", ret);
			return ret;
		}
	}

	ret = mt6771_clock_set_freq(p, p->target_freq_hz);
	if (ret)
		return ret;

	for (i = 0; i < ARRAY_SIZE(mt6771_mfg_domains); i++) {
		ret = mt6771_domain_power_on(p, &mt6771_mfg_domains[i]);
		if (ret)
			return ret;
	}

	/* Release the MFG_2D AXI bus protect, as the 4.14 power-on does. */
	writel(MT6771_MFG_PROT_STEP2_0_MASK, p->infracfg_ao + MT6771_INFRA_TOPAXI_PROTECTEN_CLR);
	writel(MT6771_MFG_PROT_STEP1_0_MASK, p->infracfg_ao + MT6771_INFRA_TOPAXI_PROTECTEN_1_CLR);

	/* Open the MFG clock gate and enable the timestamp register. */
	writel(MT6771_MFG_CG_BG3D, p->mfg_cfg + MT6771_MFG_CG_CLR);
	if (readl(p->mfg_cfg + MT6771_MFG_CG_CON) & MT6771_MFG_CG_BG3D) {
		dev_err(p->dev, "mt6771-gpu: MFG_CG still gated\n");
		return -EIO;
	}
	writel(1U, p->mfg_cfg + MT6771_MFG_TIMESTAMP);

	p->powered = true;
	dev_info(p->dev, "mt6771-gpu: powered (PWR_STATUS=0x%08x, CK_CFG_2=0x%08x, MFG %lu Hz)\n",
		 readl(p->spm + MT6771_SPM_PWR_STATUS),
		 readl(p->topckgen + MT6771_CK_CFG_2),
		 clk_get_rate(p->mfg_mux));
	return 0;
}

void mt6771_gpu_power_off(struct mt6771_gpu_power *p)
{
	/*
	 * Intentionally empty for the first bring-up. Proper power-off must
	 * disable MFG_CG first, then drop the MTCMOS domains in reverse order,
	 * and must account for the always-on VGPU/VSRAM rails and runtime PM.
	 */
	dev_dbg(p->dev, "mt6771-gpu: power_off is a no-op during bring-up\n");
}
