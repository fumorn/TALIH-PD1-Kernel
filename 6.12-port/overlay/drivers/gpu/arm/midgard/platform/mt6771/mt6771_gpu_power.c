// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal MT6771 GPU power-up for the CI image built from
 * upstream v6.12.123 + 6.12-port/overlay. That image has the slim
 * clk-mt6771 (topckgen/apmixed) but no clk-mt6771-pg.c and no mfgcfg
 * clock provider, so no MTK framework powers the MFG domains or opens
 * the MFG_CG gate. This helper does those writes directly.
 *
 * Draft only; not compiled against 6.12 yet. Register offsets and
 * sequences were taken from the 4.14 driver and the 4.14 DTS.
 */
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/regulator/consumer.h>

#include "mt6771_gpu_regs.h"
#include "mt6771_gpu_power.h"

#define MT6771_POLL_TRIES	1000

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
		dev_dbg(p->dev, "mt6771-gpu: %s already on\n", d->name);
		return 0;
	}

	/* Ask MTCMOS to power the domain. */
	writel(readl(p->spm + d->con) | MT6771_PWR_ON | MT6771_PWR_ON_2ND,
	       p->spm + d->con);
	ret = mt6771_wait_pwr_status(p, d->status, true);
	if (ret) {
		dev_err(p->dev, "mt6771-gpu: %s failed to power up\n", d->name);
		return ret;
	}

	/* Release reset, isolation and clock gate, matching 4.14 ordering. */
	writel(readl(p->spm + d->con) & ~MT6771_PWR_CLK_DIS, p->spm + d->con);
	writel(readl(p->spm + d->con) & ~MT6771_PWR_ISO, p->spm + d->con);
	writel(readl(p->spm + d->con) | MT6771_PWR_RST_B, p->spm + d->con);

	if (d->has_sram) {
		writel(readl(p->spm + d->con) & ~MT6771_PWR_SRAM_PDN,
		       p->spm + d->con);
		if (mt6771_wait_bit(p, d->con, MT6771_PWR_SRAM_PDN_ACK, false)) {
			dev_err(p->dev, "mt6771-gpu: %s SRAM PDN ack timeout\n", d->name);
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

int mt6771_gpu_power_init(struct mt6771_gpu_power *p, struct device *dev)
{
	int err;

	memset(p, 0, sizeof(*p));
	p->dev = dev;

	p->infracfg_ao = mt6771_map_compat(dev, "mediatek,scpsys", 0, "scpsys/infracfg");
	p->spm = mt6771_map_compat(dev, "mediatek,scpsys", 1, "scpsys/spm");
	p->mfg_cfg = mt6771_map_compat(dev, "mediatek,mfgcfg", 0, "mfgcfg");
	if (!p->infracfg_ao || !p->spm || !p->mfg_cfg)
		return -ENODEV;

	/* Optional for the direct path; needed only for the 26 MHz fallback. */
	p->topckgen = mt6771_map_compat(dev, "mediatek,topckgen", 0, "topckgen");
	if (!p->topckgen)
		dev_warn(dev, "mt6771-gpu: topckgen missing; clock parent/gate not forced\n");

	err = mt6771_regulator_get(dev, "vsram_gpu", &p->vsram_gpu);
	if (err)
		return err;
	err = mt6771_regulator_get(dev, "vgpu", &p->vgpu);
	if (err)
		return err;

	return 0;
}

/*
 * Put MFG root mux on clk26m and make sure its mux gate is open.
 * This avoids depending on LK MFGPLL state during the first probe.
 */
static int mt6771_clock_force_26m(struct mt6771_gpu_power *p)
{
	u32 v;

	if (!p->topckgen)
		return 0;

	v = readl(p->topckgen + MT6771_CK_CFG_2);
	if (v & MT6771_MFG_MUX_MASK) {
		/* index 0 = clk26m; CLR register bits [1:0], then trigger update. */
		writel(MT6771_MFG_MUX_MASK, p->topckgen + MT6771_CK_CFG_2_CLR);
		writel(MT6771_MFG_MUX_UPDATE, p->topckgen + MT6771_CLK_CFG_UPDATE);
		usleep_range(50, 100);
	}
	/* A set bit in the mux gate field means gated; CLR opens it. */
	if (readl(p->topckgen + MT6771_CK_CFG_2) & MT6771_MFG_MUX_GATE)
		writel(MT6771_MFG_MUX_GATE, p->topckgen + MT6771_CK_CFG_2_CLR);

	v = readl(p->topckgen + MT6771_CK_CFG_2);
	if ((v & MT6771_MFG_MUX_MASK) || (v & MT6771_MFG_MUX_GATE)) {
		dev_warn(p->dev, "mt6771-gpu: MFG clock not on clk26m/ungated: CK_CFG_2=0x%08x\n", v);
		return -EIO;
	}
	return 0;
}

int mt6771_gpu_power_on(struct mt6771_gpu_power *p)
{
	int ret, i;

	if (p->powered)
		return 0;

	/* Rails first, in the 4.14 order: VSRAM_GPU then VGPU. */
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

	/*
	 * Set a known-slow clock before powering up. At 26 MHz register access
	 * works; use CCF topckgen or MFGPLL only after this baseline works.
	 */
	ret = mt6771_clock_force_26m(p);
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
	dev_info(p->dev, "mt6771-gpu: powered (PWR_STATUS=0x%08x, CK_CFG_2=0x%08x)\n",
		 readl(p->spm + MT6771_SPM_PWR_STATUS),
		 p->topckgen ? readl(p->topckgen + MT6771_CK_CFG_2) : 0);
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
