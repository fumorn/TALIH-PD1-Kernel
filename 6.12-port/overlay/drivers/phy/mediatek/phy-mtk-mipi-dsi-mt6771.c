// SPDX-License-Identifier: GPL-2.0
/*
 * MediaTek MT6771 MIPI TX D-PHY driver.
 * Register layout and sequencing derived from vendor 4.14
 * drivers/misc/mediatek/video/mt6771/dispsys/ddp_dsi.c
 * (_DSI_PHY_clk_setting / DSI_PHY_clk_switch) and ddp_reg_mipi.h.
 */

#include "phy-mtk-io.h"
#include "phy-mtk-mipi-dsi.h"

#define MIPITX_LANE_CON		0x000c
#define MIPITX_VOLTAGE_SEL	0x0010
#define MIPITX_PLL_PWR		0x0028
#define MIPITX_PLL_CON0		0x002c
#define MIPITX_PLL_CON1		0x0030
#define MIPITX_PLL_CON4		0x003c

#define MIPITX_D2P_RTCODE	0x0100
#define MIPITX_D2P_STRIDE	0x0178

#define MIPITX_D2_SW_CTL_EN	0x0144
#define MIPITX_D0_SW_CTL_EN	0x0244
#define MIPITX_CK_CKMODE_EN	0x0328
#define MIPITX_CK_SW_CTL_EN	0x0344
#define MIPITX_D1_SW_CTL_EN	0x0444
#define MIPITX_D3_SW_CTL_EN	0x0544

#define DSI_SW_CTL_EN		BIT(0)
#define DSI_CK_CKMODE_EN	BIT(0)
#define AD_DSI_PLL_SDM_PWR_ON	BIT(0)
#define AD_DSI_PLL_SDM_ISO_EN	BIT(1)
#define RG_DSI_PLL_EN		BIT(4)
#define RG_DSI_PLL_POSDIV	GENMASK(10, 8)
#define RG_DSI_HSTX_LDO_REF_SEL	GENMASK(9, 6)

static const u32 mt6771_lane_sw_ctl_en[] = {
	MIPITX_D0_SW_CTL_EN, MIPITX_D1_SW_CTL_EN, MIPITX_D2_SW_CTL_EN,
	MIPITX_D3_SW_CTL_EN, MIPITX_CK_SW_CTL_EN,
};

static int mt6771_mipi_tx_pll_enable(struct clk_hw *hw)
{
	struct mtk_mipi_tx *mipi_tx = mtk_mipi_tx_from_clk_hw(hw);
	void __iomem *base = mipi_tx->regs;
	unsigned int txdiv, txdiv0, i;
	u64 pcw;

	dev_dbg(mipi_tx->dev, "enable: %u bps\n", mipi_tx->data_rate);

	if (mipi_tx->data_rate >= 2000000000) {
		txdiv = 1;
		txdiv0 = 0;
	} else if (mipi_tx->data_rate >= 1000000000) {
		txdiv = 2;
		txdiv0 = 1;
	} else if (mipi_tx->data_rate >= 500000000) {
		txdiv = 4;
		txdiv0 = 2;
	} else if (mipi_tx->data_rate > 250000000) {
		txdiv = 8;
		txdiv0 = 3;
	} else if (mipi_tx->data_rate >= 125000000) {
		txdiv = 16;
		txdiv0 = 4;
	} else {
		return -EINVAL;
	}

	/* step 0: IBIAS=0, BG_LPF/BG_CORE, switch off lanes */
	writel(0x00ff12e0, base + MIPITX_PLL_CON4);
	writel(0x3fff0180, base + MIPITX_LANE_CON);
	mdelay(1);
	writel(0x3fff0080, base + MIPITX_LANE_CON);
	for (i = 0; i < ARRAY_SIZE(mt6771_lane_sw_ctl_en); i++)
		mtk_phy_clear_bits(base + mt6771_lane_sw_ctl_en[i],
				   DSI_SW_CTL_EN);

	/* step 1: SDM power on, release ISO */
	mtk_phy_set_bits(base + MIPITX_PLL_PWR, AD_DSI_PLL_SDM_PWR_ON);
	udelay(1);
	mtk_phy_clear_bits(base + MIPITX_PLL_PWR, AD_DSI_PLL_SDM_ISO_EN);

	/* step 3: PCW, POSDIV, PLL enable */
	pcw = div_u64(((u64)mipi_tx->data_rate * txdiv) << 24, 26000000);
	writel(pcw, base + MIPITX_PLL_CON0);
	mtk_phy_update_field(base + MIPITX_PLL_CON1, RG_DSI_PLL_POSDIV,
			     txdiv0);
	mtk_phy_clear_bits(base + MIPITX_PLL_CON1, RG_DSI_PLL_EN);
	mdelay(1);
	mtk_phy_set_bits(base + MIPITX_PLL_CON1, RG_DSI_PLL_EN);
	mdelay(1);

	return 0;
}

static void mt6771_mipi_tx_pll_disable(struct clk_hw *hw)
{
	struct mtk_mipi_tx *mipi_tx = mtk_mipi_tx_from_clk_hw(hw);
	void __iomem *base = mipi_tx->regs;

	mtk_phy_clear_bits(base + MIPITX_PLL_CON1, RG_DSI_PLL_EN);
	mtk_phy_set_bits(base + MIPITX_PLL_PWR, AD_DSI_PLL_SDM_ISO_EN);
	mtk_phy_clear_bits(base + MIPITX_PLL_PWR, AD_DSI_PLL_SDM_PWR_ON);
}

static long mt6771_mipi_tx_pll_round_rate(struct clk_hw *hw,
					  unsigned long rate,
					  unsigned long *prate)
{
	return clamp_val(rate, 125000000, 2500000000UL);
}

static const struct clk_ops mt6771_mipi_tx_pll_ops = {
	.enable = mt6771_mipi_tx_pll_enable,
	.disable = mt6771_mipi_tx_pll_disable,
	.round_rate = mt6771_mipi_tx_pll_round_rate,
	.set_rate = mtk_mipi_tx_pll_set_rate,
	.recalc_rate = mtk_mipi_tx_pll_recalc_rate,
};

static void mt6771_mipi_tx_config_calibration(struct mtk_mipi_tx *mipi_tx)
{
	int i, j;

	/* No nvmem cell on MT6771 bringup DTS: only write valid codes. */
	for (i = 0; i < 5; i++) {
		if (!mipi_tx->rt_code[i])
			continue;
		for (j = 0; j < 10; j++)
			mtk_phy_update_bits(mipi_tx->regs + MIPITX_D2P_RTCODE +
					    i * MIPITX_D2P_STRIDE + j * 4,
					    1, (mipi_tx->rt_code[i] >> j) & 1);
	}
}

static void mt6771_mipi_tx_power_on_signal(struct phy *phy)
{
	struct mtk_mipi_tx *mipi_tx = phy_get_drvdata(phy);
	void __iomem *base = mipi_tx->regs;

	mtk_phy_update_field(base + MIPITX_VOLTAGE_SEL,
			     RG_DSI_HSTX_LDO_REF_SEL,
			     (mipi_tx->mipitx_drive - 3000) / 200);
	mt6771_mipi_tx_config_calibration(mipi_tx);
	mtk_phy_set_bits(base + MIPITX_CK_CKMODE_EN, DSI_CK_CKMODE_EN);
}

static void mt6771_mipi_tx_power_off_signal(struct phy *phy)
{
	struct mtk_mipi_tx *mipi_tx = phy_get_drvdata(phy);
	void __iomem *base = mipi_tx->regs;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(mt6771_lane_sw_ctl_en); i++)
		mtk_phy_set_bits(base + mt6771_lane_sw_ctl_en[i],
				 DSI_SW_CTL_EN);
	writel(0x3fff0180, base + MIPITX_LANE_CON);
	writel(0x3fff0000, base + MIPITX_LANE_CON);
}

const struct mtk_mipitx_data mt6771_mipitx_data = {
	.mipi_tx_clk_ops = &mt6771_mipi_tx_pll_ops,
	.mipi_tx_enable_signal = mt6771_mipi_tx_power_on_signal,
	.mipi_tx_disable_signal = mt6771_mipi_tx_power_off_signal,
};
