/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2015 MediaTek Inc.
 * Author: James Liao <jamesjj.liao@mediatek.com>
 */

#include <linux/clk-provider.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/slab.h>
#include <linux/spinlock.h>

#include "clk-gate.h"
#include "clk-mtk.h"
#include "clk-mux.h"
#include "clk-pll.h"

#include <dt-bindings/clock/mt6771-clk.h>

static DEFINE_SPINLOCK(mt6771_clk_lock);

static void __iomem *cksys_base;
static void __iomem *infracfg_base;
static void __iomem *apmixed_base;

#define IOMEM(a)		((void __force __iomem *)((a)))
#define mt_reg_sync_writel(v, a) \
	do { \
		__raw_writel((v), IOMEM(a)); \
		mb(); \
	} while (0)
#define clk_readl(addr)		__raw_readl(IOMEM(addr))
#define clk_writel(addr, val)	mt_reg_sync_writel(val, addr)
#define clk_setl(addr, val)	mt_reg_sync_writel(clk_readl(addr) | (val), addr)
#define clk_clrl(addr, val)	mt_reg_sync_writel(clk_readl(addr) & ~(val), addr)

#define PLL_EN		(0x1 << 0)
#define PLL_PWR_ON	(0x1 << 0)
#define PLL_ISO_EN	(0x1 << 1)

#define CLK_SCP_CFG_0		(cksys_base + 0x0200)
#define CLK_SCP_CFG_1		(cksys_base + 0x0204)
#define CLK_CFG_20_SET		(cksys_base + 0x0644)

#define INFRA_PDN_SET0		(infracfg_base + 0x0080)
#define INFRA_PDN_SET1		(infracfg_base + 0x0088)
#define INFRA_PDN_SET2		(infracfg_base + 0x00A4)
#define INFRA_PDN_SET3		(infracfg_base + 0x00C0)
#define INFRA_TOPAXI_SI0_CTL	(infracfg_base + 0x0200)

#define AP_PLL_CON3		(apmixed_base + 0x000C)
#define AP_PLL_CON4		(apmixed_base + 0x0010)
#define AP_PLL_CON6		(apmixed_base + 0x0018)
#define UNIVPLL_CON0		(apmixed_base + 0x0230)
#define UNIVPLL_PWR_CON0	(apmixed_base + 0x023C)
#define TVDPLL_CON0		(apmixed_base + 0x0260)
#define TVDPLL_PWR_CON0	(apmixed_base + 0x026C)
#define APLL1_CON0		(apmixed_base + 0x02A0)
#define APLL1_PWR_CON0		(apmixed_base + 0x02B0)
#define APLL2_CON0		(apmixed_base + 0x02B4)
#define APLL2_PWR_CON0		(apmixed_base + 0x02C4)

#define MT_CCF_BRINGUP 1
#define INFRA_CG0 0x03afb900
#define INFRA_CG1 0x0a040802
#define INFRA_CG2 0x00000881
#define INFRA_CG3 0x000001c7

#define CK_CFG_0 0x40
#define CK_CFG_0_SET 0x44
#define CK_CFG_0_CLR 0x48
#define CK_CFG_1 0x50
#define CK_CFG_1_SET 0x54
#define CK_CFG_1_CLR 0x58
#define CK_CFG_2 0x60
#define CK_CFG_2_SET 0x64
#define CK_CFG_2_CLR 0x68
#define CK_CFG_3 0x70
#define CK_CFG_3_SET 0x74
#define CK_CFG_3_CLR 0x78
#define CK_CFG_4 0x80
#define CK_CFG_4_SET 0x84
#define CK_CFG_4_CLR 0x88
#define CK_CFG_5 0x90
#define CK_CFG_5_SET 0x94
#define CK_CFG_5_CLR 0x98
#define CK_CFG_6 0xa0
#define CK_CFG_6_SET 0xa4
#define CK_CFG_6_CLR 0xa8
#define CK_CFG_7 0xb0
#define CK_CFG_7_SET 0xb4
#define CK_CFG_7_CLR 0xb8
#define CK_CFG_8 0xc0
#define CK_CFG_8_SET 0xc4
#define CK_CFG_8_CLR 0xc8
#define CK_CFG_9 0xd0
#define CK_CFG_9_SET 0xd4
#define CK_CFG_9_CLR 0xd8
#define CK_CFG_10 0xe0
#define CK_CFG_10_SET 0xe4
#define CK_CFG_10_CLR 0xe8
#define CLK_CFG_UPDATE 0x004
#define CLK_CFG_UPDATE1 0x008

static const struct mtk_fixed_clk fixed_clks[]  = {
	FIXED_CLK(TOP_CLK26M, "f_f26m_ck", "clk26m", 26000000),
};

static const struct mtk_fixed_factor top_divs[]  = {
	FACTOR(TOP_CLK13M, "clk13m", "clk26m", 1,
		2),
	FACTOR(TOP_F26M_CK_D2, "csw_f26m_ck_d2", "clk26m", 1,
		2),
	FACTOR(TOP_SYSPLL_CK, "syspll_ck", "mainpll", 1,
		1),
	FACTOR(TOP_SYSPLL_D2, "syspll_d2", "syspll_ck", 1,
		2),
	FACTOR(TOP_SYSPLL_D2_D2, "syspll_d2_d2", "syspll_d2", 1,
		2),
	FACTOR(TOP_SYSPLL_D2_D4, "syspll_d2_d4", "syspll_d2", 1,
		4),
	FACTOR(TOP_SYSPLL_D2_D8, "syspll_d2_d8", "syspll_d2", 1,
		8),
	FACTOR(TOP_SYSPLL_D2_D16, "syspll_d2_d16", "syspll_d2", 1,
		16),

	FACTOR(TOP_SYSPLL_D3, "syspll_d3", "mainpll", 1,
		3),
	FACTOR(TOP_SYSPLL_D3_D2, "syspll_d3_d2", "syspll_d3", 1,
		2),
	FACTOR(TOP_SYSPLL_D3_D4, "syspll_d3_d4", "syspll_d3", 1,
		4),
	FACTOR(TOP_SYSPLL_D3_D8, "syspll_d3_d8", "syspll_d3", 1,
		8),

	FACTOR(TOP_SYSPLL_D5, "syspll_d5", "mainpll", 1,
		5),
	FACTOR(TOP_SYSPLL_D5_D2, "syspll_d5_d2", "syspll_d5", 1,
		2),
	FACTOR(TOP_SYSPLL_D5_D4, "syspll_d5_d4", "syspll_d5", 1,
		4),

	FACTOR(TOP_SYSPLL_D7, "syspll_d7", "mainpll", 1,
		7),
	FACTOR(TOP_SYSPLL_D7_D2, "syspll_d7_d2", "syspll_d7", 1,
		2),
	FACTOR(TOP_SYSPLL_D7_D4, "syspll_d7_d4", "syspll_d7", 1,
		4),

	FACTOR(TOP_UNIVPLL_CK, "univpll", "univ2pll", 1,
		2),
	FACTOR(TOP_UNIVPLL_D2, "univpll_d2", "univpll", 1,
		2),
	FACTOR(TOP_UNIVPLL_D2_D2, "univpll_d2_d2", "univpll_d2", 1,
		2),
	FACTOR(TOP_UNIVPLL_D2_D4, "univpll_d2_d4", "univpll_d2", 1,
		4),
	FACTOR(TOP_UNIVPLL_D2_D8, "univpll_d2_d8", "univpll_d2", 1,
		8),


	FACTOR(TOP_UNIVPLL_D3, "univpll_d3", "univpll", 1,
		3),
	FACTOR(TOP_UNIVPLL_D3_D16, "univpll_d3_d16", "univpll_d3", 1, 16),
	FACTOR(TOP_UNIVPLL_D3_D2, "univpll_d3_d2", "univpll_d3", 1,
		2),
	FACTOR(TOP_UNIVPLL_D3_D4, "univpll_d3_d4", "univpll_d3", 1,
		4),
	FACTOR(TOP_UNIVPLL_D3_D8, "univpll_d3_d8", "univpll_d3", 1,
		8),

	FACTOR(TOP_UNIVPLL_D5, "univpll_d5", "univpll", 1,
		5),
	FACTOR(TOP_UNIVPLL_D5_D2, "univpll_d5_d2", "univpll_d5", 1,
		2),
	FACTOR(TOP_UNIVPLL_D5_D4, "univpll_d5_d4", "univpll_d5", 1,
		4),
	FACTOR(TOP_UNIVPLL_D5_D8, "univpll_d5_d8", "univpll_d5", 1,
		8),

	FACTOR(TOP_UNIVPLL_D7, "univpll_d7", "univpll", 1,
		7),

	FACTOR(TOP_UNIVP_192M_CK, "univ_192m_ck", "univ2pll", 1, 13),
	FACTOR(TOP_UNIVP_192M_D2, "univ_192m_d2", "univ_192m_ck", 1,
		2),
	FACTOR(TOP_UNIVP_192M_D4, "univ_192m_d4", "univ_192m_ck", 1,
		4),
	FACTOR(TOP_UNIVP_192M_D8, "univ_192m_d8", "univ_192m_ck", 1,
		8),
	FACTOR(TOP_UNIVP_192M_D16, "univ_192m_d16", "univ_192m_ck", 1,
		16),
	FACTOR(TOP_UNIVP_192M_D32, "univ_192m_d32", "univ_192m_ck", 1,
		32),

	FACTOR(TOP_APLL1_CK, "apll1_ck", "apll1", 1,
		1),
	FACTOR(TOP_APLL1_D2, "apll1_d2", "apll1", 1,
		2),
	FACTOR(TOP_APLL1_D4, "apll1_d4", "apll1", 1,
		4),
	FACTOR(TOP_APLL1_D8, "apll1_d8", "apll1", 1,
		8),
	FACTOR(TOP_APLL2_CK, "apll2_ck", "apll2", 1,
		1),
	FACTOR(TOP_APLL2_D2, "apll2_d2", "apll2", 1,
		2),
	FACTOR(TOP_APLL2_D4, "apll2_d4", "apll2", 1,
		4),
	FACTOR(TOP_APLL2_D8, "apll2_d8", "apll2", 1,
		8),
	FACTOR(TOP_TVDPLL_CK, "tvdpll_ck", "tvdpll", 1,
		1),
	FACTOR(TOP_TVDPLL_D2, "tvdpll_d2", "tvdpll_ck", 1,
		2),
	FACTOR(TOP_TVDPLL_D4, "tvdpll_d4", "tvdpll", 1,
		4),
	FACTOR(TOP_TVDPLL_D8, "tvdpll_d8", "tvdpll", 1,
		8),
	FACTOR(TOP_TVDPLL_D16, "tvdpll_d16", "tvdpll", 1,
		16),

	FACTOR(TOP_MMPLL_CK, "mmpll_ck", "mmpll", 1,
		1),
	FACTOR(TOP_MMPLL_D4, "mmpll_d4", "mmpll", 1,
		4),
	FACTOR(TOP_MMPLL_D4_D2, "mmpll_d4_d2", "mmpll_d4", 1,
		2),
	FACTOR(TOP_MMPLL_D4_D4, "mmpll_d4_d4", "mmpll_d4", 1,
		4),
	FACTOR(TOP_MMPLL_D5, "mmpll_d5", "mmpll", 1,
		5),
	FACTOR(TOP_MMPLL_D5_D2, "mmpll_d5_d2", "mmpll_d5", 1,
		2),
	FACTOR(TOP_MMPLL_D5_D4, "mmpll_d5_d4", "mmpll_d5", 1,
		4),
	FACTOR(TOP_MMPLL_D6, "mmpll_d6", "mmpll", 1,
		6),
	FACTOR(TOP_MMPLL_D7, "mmpll_d7", "mmpll", 1,
		7),

	FACTOR(TOP_MFGPLL_CK, "mfgpll_ck", "mfgpll", 1,
		1),

	FACTOR(TOP_MSDCPLL_CK, "msdcpll_ck", "msdcpll", 1,
		1),
	FACTOR(TOP_MSDCPLL_D2, "msdcpll_d2", "msdcpll", 1,
		2),
	FACTOR(TOP_MSDCPLL_D4, "msdcpll_d4", "msdcpll", 1,
		4),
	FACTOR(TOP_MSDCPLL_D8, "msdcpll_d8", "msdcpll", 1,
		8),
	FACTOR(TOP_MSDCPLL_D16, "msdcpll_d16", "msdcpll", 1,
		16),
	FACTOR(TOP_AD_OSC_CK, "ad_osc_ck", "clk26m", 1,
		1),
	FACTOR(TOP_OSC_D2, "osc_d2", "clk26m", 1,
		2),
	FACTOR(TOP_OSC_D4, "osc_d4", "clk26m", 1,
		4),
	FACTOR(TOP_OSC_D8, "osc_d8", "clk26m", 1,
		8),
	FACTOR(TOP_OSC_D16, "osc_d16", "clk26m", 1,
		16),
};


static const char * const axi_parents[]  = {
	"clk26m",
	"syspll_d2_d4",
	"syspll_d7",
	"osc_d4"
};

static const char * const mm_parents[]  = {
	"clk26m",
	"mmpll_d7",
	"syspll_d3",
	"univpll_d2_d2",
	"syspll_d2_d2",
	"syspll_d3_d2"
};

static const char * const img_parents[]  = {
	"clk26m",
	"mmpll_d6",
	"univpll_d3",
	"syspll_d3",
	"univpll_d2_d2",
	"syspll_d2_d2",
	"univpll_d3_d2",
	"syspll_d3_d2"
};

static const char * const cam_parents[]  = {
	"clk26m",
	"syspll_d2",
	"mmpll_d6",
	"syspll_d3",
	"mmpll_d7",
	"univpll_d3",
	"univpll_d2_d2",
	"syspll_d2_d2",
	"syspll_d3_d2",
	"univpll_d3_d2"
};

static const char * const dsp_parents[]  = {
	"clk26m",
	"mmpll_d6",
	"mmpll_d7",
	"univpll_d3",
	"syspll_d3",
	"univpll_d2_d2",
	"syspll_d2_d2",
	"univpll_d3_d2",
	"syspll_d3_d2"
};

static const char * const dsp1_parents[]  = {
	"clk26m",
	"mmpll_d6",
	"mmpll_d7",
	"univpll_d3",
	"syspll_d3",
	"univpll_d2_d2",
	"syspll_d2_d2",
	"univpll_d3_d2",
	"syspll_d3_d2"
};

static const char * const dsp2_parents[]  = {
	"clk26m",
	"mmpll_d6",
	"mmpll_d7",
	"univpll_d3",
	"syspll_d3",
	"univpll_d2_d2",
	"syspll_d2_d2",
	"univpll_d3_d2",
	"syspll_d3_d2"
};

static const char * const ipu_if_parents[]  = {
	"clk26m",
	"mmpll_d6",
	"mmpll_d7",
	"univpll_d3",
	"syspll_d3",
	"univpll_d2_d2",
	"syspll_d2_d2",
	"univpll_d3_d2",
	"syspll_d3_d2"
};

static const char * const mfg_parents[]  = {
	"clk26m",
	"mfgpll_ck",
	"univpll_d3",
	"syspll_d3"
};

static const char * const f52m_mfg_parents[]  = {
	"clk26m",
	"univpll_d3_d2",
	"univpll_d3_d4",
	"univpll_d3_d8"
};

static const char * const camtg_parents[]  = {
	"clk26m",
	"univ_192m_d8",
	"univpll_d3_d8",
	"univ_192m_d4",
	"univpll_d3_d16",
	"csw_f26m_ck_d2",
	"univ_192m_d16",
	"univ_192m_d32"
};

static const char * const camtg2_parents[]  = {
	"clk26m",
	"univ_192m_d8",
	"univpll_d3_d8",
	"univ_192m_d4",
	"univpll_d3_d16",
	"csw_f26m_ck_d2",
	"univ_192m_d16",
	"univ_192m_d32"
};

static const char * const camtg3_parents[]  = {
	"clk26m",
	"univ_192m_d8",
	"univpll_d3_d8",
	"univ_192m_d4",
	"univpll_d3_d16",
	"csw_f26m_ck_d2",
	"univ_192m_d16",
	"univ_192m_d32"
};

static const char * const camtg4_parents[]  = {
	"clk26m",
	"univ_192m_d8",
	"univpll_d3_d8",
	"univ_192m_d4",
	"univpll_d3_d16",
	"csw_f26m_ck_d2",
	"univ_192m_d16",
	"univ_192m_d32"
};

static const char * const uart_parents[]  = {
	"clk26m",
	"univpll_d3_d8"
};

static const char * const spi_parents[]  = {
	"clk26m",
	"syspll_d5_d2",
	"syspll_d3_d4",
	"msdcpll_d4"
};

static const char * const msdc50_hclk_parents[]  = {
	"clk26m",
	"syspll_d2_d2",
	"syspll_d3_d2"
};

static const char * const msdc50_0_parents[]  = {
	"clk26m",
	"msdcpll_ck",
	"msdcpll_d2",
	"univpll_d2_d4",
	"syspll_d3_d2",
	"univpll_d2_d2"
};

static const char * const msdc30_1_parents[]  = {
	"clk26m",
	"univpll_d3_d2",
	"syspll_d3_d2",
	"syspll_d7",
	"msdcpll_d2"
};

static const char * const msdc30_2_parents[]  = {
	"clk26m",
	"univpll_d3_d2",
	"syspll_d3_d2",
	"syspll_d7",
	"msdcpll_d2"
};

static const char * const audio_parents[]  = {
	"clk26m",
	"syspll_d5_d4",
	"syspll_d7_d4",
	"syspll_d2_d16"
};

static const char * const aud_intbus_parents[]  = {
	"clk26m",
	"syspll_d2_d4",
	"syspll_d7_d2"
};

static const char * const pmicspi_parents[]  = {
	"clk26m",
	"syspll_d2_d8",
	"osc_d8"
};

static const char * const fpwrap_ulposc_parents[]  = {
	"clk26m",
	"osc_d16",
	"osc_d4",
	"osc_d8"
};

static const char * const atb_parents[]  = {
	"clk26m",
	"syspll_d2_d2",
	"syspll_d5"
};

static const char * const sspm_parents[]  = {
	"clk26m",
	"univpll_d2_d4",
	"syspll_d2_d2",
	"univpll_d2_d2",
	"syspll_d3"
};

static const char * const dpi0_parents[]  = {
	"clk26m",
	"tvdpll_d2",
	"tvdpll_d4",
	"tvdpll_d8",
	"tvdpll_d16",
	"univpll_d5_d2",
	"univpll_d3_d4",
	"syspll_d3_d4",
	"univpll_d3_d8"
};

static const char * const scam_parents[]  = {
	"clk26m",
	"syspll_d5_d2"
};

static const char * const disppwm_parents[]  = {
	"clk26m",
	"univpll_d3_d4",
	"osc_d2",
	"osc_d4",
	"osc_d16"
};

static const char * const usb_top_parents[]  = {
	"clk26m",
	"univpll_d5_d4",
	"univpll_d3_d4",
	"univpll_d5_d2"
};


static const char * const ssusb_top_xhci_parents[]  = {
	"clk26m",
	"univpll_d5_d4",
	"univpll_d3_d4",
	"univpll_d5_d2"
};

static const char * const spm_parents[]  = {
	"clk26m",
	"syspll_d2_d8"
};

static const char * const i2c_parents[]  = {
	"clk26m",
	"syspll_d2_d8",
	"univpll_d5_d2"
};

static const char * const scp_parents[]  = {
	"clk26m",
	"univpll_d2_d8",
	"syspll_d5",
	"syspll_d2_d2",
	"univpll_d2_d2",
	"syspll_d3",
	"univpll_d3"
};

static const char * const seninf_parents[]  = {
	"clk26m",
	"univpll_d2_d2",
	"univpll_d3_d2",
	"univpll_d2_d4"
};

static const char * const dxcc_parents[]  = {
	"clk26m",
	"syspll_d2_d2",
	"syspll_d2_d4",
	"syspll_d2_d8"
};

static const char * const aud_engen1_parents[]  = {
	"clk26m",
	"apll1_d2",
	"apll1_d4",
	"apll1_d8"
};

static const char * const aud_engen2_parents[]  = {
	"clk26m",
	"apll2_d2",
	"apll2_d4",
	"apll2_d8"
};

static const char * const faes_ufsfde_parents[]  = {
	"clk26m",
	"syspll_d2",
	"syspll_d2_d2",
	"syspll_d3",
	"syspll_d2_d4",
	"univpll_d3"
};

static const char * const fufs_parents[]  = {
	"clk26m",
	"syspll_d2_d4",
	"syspll_d2_d8",
	"syspll_d2_d16"
};

static const char * const aud_1_parents[]  = {
	"clk26m",
	"apll1_ck"
};

static const char * const aud_2_parents[]  = {
	"clk26m",
	"apll2_ck"
};


#define INVALID_UPDATE_REG 0xFFFFFFFF
#define INVALID_UPDATE_SHIFT -1
#define INVALID_MUX_GATE -1

static const struct mtk_mux top_muxes[]  = {
#if 0/*MT_CCF_BRINGUP*/
#else
	/* CLK_CFG_0 */
	GATE_CLR_SET_UPD_FLAGS(TOP_MUX_AXI, "axi_sel", axi_parents,
		CK_CFG_0,
		CK_CFG_0_SET, CK_CFG_0_CLR, 0, 2,
		0, INVALID_UPDATE_REG, INVALID_UPDATE_SHIFT,
		CLK_IS_CRITICAL | CLK_SET_RATE_PARENT,
		mtk_mux_clr_set_upd_ops),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_MM, "mm_sel", mm_parents, CK_CFG_0,
		CK_CFG_0_SET, CK_CFG_0_CLR, 8, 3, 15, CLK_CFG_UPDATE, 1),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_IMG, "img_sel", img_parents, CK_CFG_0,
		CK_CFG_0_SET, CK_CFG_0_CLR, 16, 3, 23, CLK_CFG_UPDATE, 2),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_CAM, "cam_sel", cam_parents, CK_CFG_0,
		CK_CFG_0_SET, CK_CFG_0_CLR, 24, 4, 31, CLK_CFG_UPDATE, 3),

	/* CLK_CFG_1 */
	MUX_GATE_CLR_SET_UPD(TOP_MUX_DSP, "dsp_sel", dsp_parents, CK_CFG_1,
		CK_CFG_1_SET, CK_CFG_1_CLR, 0, 4, 7, CLK_CFG_UPDATE, 4),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_DSP1, "dsp1_sel", dsp1_parents, CK_CFG_1,
		CK_CFG_1_SET, CK_CFG_1_CLR, 8, 4, 15, CLK_CFG_UPDATE, 5),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_DSP2, "dsp2_sel", dsp2_parents, CK_CFG_1,
		CK_CFG_1_SET, CK_CFG_1_CLR, 16, 4, 23, CLK_CFG_UPDATE, 6),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_IPU_IF, "ipu_if_sel", ipu_if_parents, CK_CFG_1,
		CK_CFG_1_SET, CK_CFG_1_CLR, 24, 4, 31, CLK_CFG_UPDATE, 7),


	/* CLK_CFG_2 */
	MUX_GATE_CLR_SET_UPD(TOP_MUX_MFG, "mfg_sel", mfg_parents, CK_CFG_2,
		CK_CFG_2_SET, CK_CFG_2_CLR, 0, 2, 7, CLK_CFG_UPDATE, 8),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_F52M_MFG, "f52m_mfg_sel",
		f52m_mfg_parents, CK_CFG_2, CK_CFG_2_SET, CK_CFG_2_CLR,
		8, 2, 15, CLK_CFG_UPDATE, 9),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_CAMTG, "camtg_sel", camtg_parents, CK_CFG_2,
		CK_CFG_2_SET, CK_CFG_2_CLR, 16, 3, 23, CLK_CFG_UPDATE, 10),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_CAMTG2, "camtg2_sel", camtg2_parents, CK_CFG_2,
		CK_CFG_2_SET, CK_CFG_2_CLR, 24, 3, 31, CLK_CFG_UPDATE, 11),

	/* CLK_CFG_3 */
	MUX_GATE_CLR_SET_UPD(TOP_MUX_CAMTG3, "camtg3_sel", camtg3_parents, CK_CFG_3,
		CK_CFG_3_SET, CK_CFG_3_CLR, 0, 3, 7, CLK_CFG_UPDATE, 12),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_CAMTG4, "camtg4_sel", camtg4_parents, CK_CFG_3,
		CK_CFG_3_SET, CK_CFG_3_CLR, 8, 3, 15, CLK_CFG_UPDATE, 13),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_UART, "uart_sel", uart_parents, CK_CFG_3,
		CK_CFG_3_SET, CK_CFG_3_CLR, 16, 1, 23, CLK_CFG_UPDATE, 14),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_SPI, "spi_sel", spi_parents, CK_CFG_3,
		CK_CFG_3_SET, CK_CFG_3_CLR, 24, 2, 31, CLK_CFG_UPDATE, 15),

	/* CLK_CFG_4 */
	MUX_GATE_CLR_SET_UPD(TOP_MUX_MSDC50_0_HCLK, "msdc50_hclk_sel",
		msdc50_hclk_parents, CK_CFG_4, CK_CFG_4_SET, CK_CFG_4_CLR,
		0, 2, 7, CLK_CFG_UPDATE, 16),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_MSDC50_0, "msdc50_0_sel",
		msdc50_0_parents, CK_CFG_4, CK_CFG_4_SET, CK_CFG_4_CLR,
		8, 3, 15, CLK_CFG_UPDATE, 17),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_MSDC30_1, "msdc30_1_sel",
		msdc30_1_parents, CK_CFG_4, CK_CFG_4_SET, CK_CFG_4_CLR,
		16, 3, 23, CLK_CFG_UPDATE, 18),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_MSDC30_2, "msdc30_2_sel",
		msdc30_2_parents, CK_CFG_4, CK_CFG_4_SET, CK_CFG_4_CLR,
		24, 3, 31, CLK_CFG_UPDATE, 19),

	/* CLK_CFG_5 */
	MUX_GATE_CLR_SET_UPD(TOP_MUX_AUDIO, "audio_sel", audio_parents, CK_CFG_5,
		CK_CFG_5_SET, CK_CFG_5_CLR, 0, 2, 7, CLK_CFG_UPDATE, 20),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_AUD_INTBUS, "aud_intbus_sel",
		aud_intbus_parents, CK_CFG_5, CK_CFG_5_SET, CK_CFG_5_CLR,
		8, 2, 15, CLK_CFG_UPDATE, 21),
	MUX_GATE_CLR_SET_UPD_FLAGS(TOP_MUX_PMICSPI, "pmicspi_sel",
		pmicspi_parents, CK_CFG_5, CK_CFG_5_SET, CK_CFG_5_CLR,
		16, 2, 23, CLK_CFG_UPDATE, 22,
		CLK_IS_CRITICAL | CLK_SET_RATE_PARENT),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_FPWRAP_ULPOSC, "fpwrap_ulposc_sel",
		fpwrap_ulposc_parents, CK_CFG_5, CK_CFG_5_SET, CK_CFG_5_CLR,
		24, 2, 31, CLK_CFG_UPDATE, 23),

	/* CLK_CFG_6 */
	MUX_GATE_CLR_SET_UPD(TOP_MUX_ATB, "atb_sel", atb_parents, CK_CFG_6,
		CK_CFG_6_SET, CK_CFG_6_CLR, 0, 2, 7, CLK_CFG_UPDATE, 24),
	MUX_GATE_CLR_SET_UPD_FLAGS(TOP_MUX_SSPM, "sspm_sel", sspm_parents,
		CK_CFG_6, CK_CFG_6_SET, CK_CFG_6_CLR, 8, 3, 15,
		CLK_CFG_UPDATE, 25, CLK_IS_CRITICAL | CLK_SET_RATE_PARENT),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_DPI0, "dpi0_sel", dpi0_parents, CK_CFG_6,
		CK_CFG_6_SET, CK_CFG_6_CLR, 16, 4, 23, CLK_CFG_UPDATE, 26),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_SCAM, "scam_sel", scam_parents, CK_CFG_6,
		CK_CFG_6_SET, CK_CFG_6_CLR, 24, 1, 31, CLK_CFG_UPDATE, 27),

	/* CLK_CFG_7 */
	MUX_GATE_CLR_SET_UPD(TOP_MUX_DISP_PWM, "disppwm_sel",
		disppwm_parents, CK_CFG_7, CK_CFG_7_SET, CK_CFG_7_CLR,
		0, 3, 7, CLK_CFG_UPDATE, 28),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_USB_TOP, "usb_top_sel",
		usb_top_parents, CK_CFG_7, CK_CFG_7_SET, CK_CFG_7_CLR,
		8, 2, 15, CLK_CFG_UPDATE, 29),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_SSUSB_TOP_XHCI, "ssusb_top_xhci_sel",
		ssusb_top_xhci_parents, CK_CFG_7, CK_CFG_7_SET, CK_CFG_7_CLR,
		16, 2, 23, CLK_CFG_UPDATE, 30),
	MUX_GATE_CLR_SET_UPD_FLAGS(TOP_MUX_SPM, "spm_sel", spm_parents,
		CK_CFG_7, CK_CFG_7_SET, CK_CFG_7_CLR, 24, 1, 31,
		CLK_CFG_UPDATE1, 0, CLK_IS_CRITICAL | CLK_SET_RATE_PARENT),

	/* CLK_CFG_8 */
	MUX_GATE_CLR_SET_UPD(TOP_MUX_I2C, "i2c_sel", i2c_parents, CK_CFG_8,
		CK_CFG_8_SET, CK_CFG_8_CLR, 0, 2, 7, CLK_CFG_UPDATE1, 1),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_SCP, "scp_sel", scp_parents, CK_CFG_8,
		CK_CFG_8_SET, CK_CFG_8_CLR, 8, 3, 15, CLK_CFG_UPDATE1, 2),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_SENINF, "seninf_sel", seninf_parents, CK_CFG_8,
		CK_CFG_8_SET, CK_CFG_8_CLR, 16, 2, 23, CLK_CFG_UPDATE1, 3),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_DXCC, "dxcc_sel", dxcc_parents, CK_CFG_8,
		CK_CFG_8_SET, CK_CFG_8_CLR, 24, 2, 31, CLK_CFG_UPDATE1, 4),

	/* CLK_CFG_9 */
	MUX_GATE_CLR_SET_UPD(TOP_MUX_AUD_ENG1, "aud_eng1_sel",
		aud_engen1_parents, CK_CFG_9, CK_CFG_9_SET, CK_CFG_9_CLR,
		0, 2, 7, CLK_CFG_UPDATE1, 5),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_AUD_ENG2, "aud_eng2_sel",
		aud_engen2_parents, CK_CFG_9, CK_CFG_9_SET, CK_CFG_9_CLR,
		8, 2, 15, CLK_CFG_UPDATE1, 6),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_FAES_UFSFDE, "faes_ufsfde_sel",
		faes_ufsfde_parents, CK_CFG_9, CK_CFG_9_SET, CK_CFG_9_CLR,
		16, 3, 23, CLK_CFG_UPDATE1, 7),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_FUFS, "fufs_sel", fufs_parents, CK_CFG_9,
		CK_CFG_9_SET, CK_CFG_9_CLR, 24, 2, 31, CLK_CFG_UPDATE1, 8),
	/* CLK_CFG_10 */
	MUX_GATE_CLR_SET_UPD(TOP_MUX_AUD_1, "aud_1_sel", aud_1_parents, CK_CFG_10,
		CK_CFG_10_SET, CK_CFG_10_CLR, 0, 1, 7, CLK_CFG_UPDATE1, 9),
	MUX_GATE_CLR_SET_UPD(TOP_MUX_AUD_2, "aud_2_sel", aud_2_parents, CK_CFG_10,
		CK_CFG_10_SET, CK_CFG_10_CLR, 8, 1, 15, CLK_CFG_UPDATE1, 10),
#endif
};


static const struct mtk_gate_regs infra0_cg_regs = {
	.set_ofs = 0x80,
	.clr_ofs = 0x84,
	.sta_ofs = 0x90,
};

static const struct mtk_gate_regs infra1_cg_regs = {
	.set_ofs = 0x88,
	.clr_ofs = 0x8c,
	.sta_ofs = 0x94,
};

static const struct mtk_gate_regs infra2_cg_regs = {
	.set_ofs = 0xa4,
	.clr_ofs = 0xa8,
	.sta_ofs = 0xac,
};

static const struct mtk_gate_regs infra3_cg_regs = {
	.set_ofs = 0xc0,
	.clr_ofs = 0xc4,
	.sta_ofs = 0xc8,
};

#define GATE_INFRA0(_id, _name, _parent, _shift) {	\
		.id = _id,				\
		.name = _name,				\
		.parent_name = _parent,			\
		.regs = &infra0_cg_regs,		\
		.shift = _shift,			\
		.ops = &mtk_clk_gate_ops_setclr,	\
	}

#define GATE_INFRA1(_id, _name, _parent, _shift) {	\
		.id = _id,				\
		.name = _name,				\
		.parent_name = _parent,			\
		.regs = &infra1_cg_regs,		\
		.shift = _shift,			\
		.ops = &mtk_clk_gate_ops_setclr,	\
	}

#define GATE_INFRA2(_id, _name, _parent, _shift) {	\
		.id = _id,				\
		.name = _name,				\
		.parent_name = _parent,			\
		.regs = &infra2_cg_regs,		\
		.shift = _shift,			\
		.ops = &mtk_clk_gate_ops_setclr,	\
	}

#define GATE_INFRA3(_id, _name, _parent, _shift) {	\
		.id = _id,				\
		.name = _name,				\
		.parent_name = _parent,			\
		.regs = &infra3_cg_regs,		\
		.shift = _shift,			\
		.ops = &mtk_clk_gate_ops_setclr,	\
	}

#define GATE_INFRA2_FLAGS(_id, _name, _parent, _shift, _flags) \
	GATE_MTK_FLAGS(_id, _name, _parent, &infra2_cg_regs, _shift, \
		&mtk_clk_gate_ops_setclr, _flags)

#define GATE_INFRA3_FLAGS(_id, _name, _parent, _shift, _flags) \
	GATE_MTK_FLAGS(_id, _name, _parent, &infra3_cg_regs, _shift, \
		&mtk_clk_gate_ops_setclr, _flags)

#define GATE_INFRA0_FLAGS(_id, _name, _parent, _shift, _flags) \
	GATE_MTK_FLAGS(_id, _name, _parent, &infra0_cg_regs, _shift, \
		&mtk_clk_gate_ops_setclr, _flags)

static const struct mtk_gate infra_clks[]  = {
	/* INFRA0 */
	GATE_INFRA0_FLAGS(INFRACFG_AO_PMIC_CG_TMR, "infra_pmic_tmr",
		"axi_sel", 0, CLK_IS_CRITICAL),
	GATE_INFRA0_FLAGS(INFRACFG_AO_PMIC_CG_AP, "infra_pmic_ap",
		"axi_sel", 1, CLK_IS_CRITICAL),
	GATE_INFRA0_FLAGS(INFRACFG_AO_PMIC_CG_MD, "infra_pmic_md",
		"axi_sel", 2, CLK_IS_CRITICAL),
	GATE_INFRA0_FLAGS(INFRACFG_AO_PMIC_CG_CONN, "infra_pmic_conn",
		"axi_sel", 3, CLK_IS_CRITICAL),
	GATE_INFRA0(INFRACFG_AO_SCPSYS_CG, "infra_scp",
		"axi_sel", 4),
	GATE_INFRA0(INFRACFG_AO_SEJ_CG, "infra_sej",
		"f_f26m_ck", 5),
	GATE_INFRA0(INFRACFG_AO_APXGPT_CG, "infra_apxgpt",
		"axi_sel", 6),
	GATE_INFRA0(INFRACFG_AO_ICUSB_CG, "infra_icusb",
		"axi_sel", 8),
	GATE_INFRA0(INFRACFG_AO_GCE_CG, "infra_gce",
		"axi_sel", 9),
	GATE_INFRA0(INFRACFG_AO_THERM_CG, "infra_therm",
		"axi_sel", 10),
	GATE_INFRA0(INFRACFG_AO_I2C0_CG, "infra_i2c0",
		"i2c_sel", 11),
	GATE_INFRA0(INFRACFG_AO_I2C1_CG, "infra_i2c1",
		"i2c_sel", 12),
	GATE_INFRA0(INFRACFG_AO_I2C2_CG, "infra_i2c2",
		"i2c_sel", 13),
	GATE_INFRA0(INFRACFG_AO_I2C3_CG, "infra_i2c3",
		"i2c_sel", 14),
	GATE_INFRA0(INFRACFG_AO_PWM_HCLK_CG, "infra_pwm_hclk",
		"axi_sel", 15),
	GATE_INFRA0(INFRACFG_AO_PWM1_CG, "infra_pwm1",
		"i2c_sel", 16),
	GATE_INFRA0(INFRACFG_AO_PWM2_CG, "infra_pwm2",
		"i2c_sel", 17),
	GATE_INFRA0(INFRACFG_AO_PWM3_CG, "infra_pwm3",
		"i2c_sel", 18),
	GATE_INFRA0(INFRACFG_AO_PWM4_CG, "infra_pwm4",
		"i2c_sel", 19),
	GATE_INFRA0(INFRACFG_AO_PWM_CG, "infra_pwm",
		"i2c_sel", 21),
	GATE_INFRA0(INFRACFG_AO_UART0_CG, "infra_uart0",
		"uart_sel", 22),
	GATE_INFRA0(INFRACFG_AO_UART1_CG, "infra_uart1",
		"uart_sel", 23),
	GATE_INFRA0(INFRACFG_AO_UART2_CG, "infra_uart2",
		"uart_sel", 24),
	GATE_INFRA0(INFRACFG_AO_UART3_CG, "infra_uart3",
		"uart_sel", 25),
	GATE_INFRA0(INFRACFG_AO_GCE_26M_CG, "infra_gce_26m",
		"axi_sel", 27),
	GATE_INFRA0(INFRACFG_AO_CQ_DMA_FPC_CG, "infra_cqdma_fpc",
		"axi_sel", 28),
	GATE_INFRA0(INFRACFG_AO_BTIF_CG, "infra_btif",
		"axi_sel", 31),
	/* INFRA1 */
	GATE_INFRA1(INFRACFG_AO_SPI0_CG, "infra_spi0",
		"spi_sel", 1),
	GATE_INFRA1(INFRACFG_AO_MSDC0_CG, "infra_msdc0",
		"msdc50_hclk_sel", 2),
	GATE_INFRA1(INFRACFG_AO_MSDC1_CG, "infra_msdc1",
		"axi_sel", 4),
	GATE_INFRA1(INFRACFG_AO_MSDC2_CG, "infra_msdc2",
		"axi_sel", 5),
	GATE_INFRA1(INFRACFG_AO_MSDC0_SCK_CG, "infra_msdc0_sck",
		"msdc50_0_sel", 6),
	GATE_INFRA1(INFRACFG_AO_DVFSRC_CG, "infra_dvfsrc",
		"f_f26m_ck", 7),
	GATE_INFRA1(INFRACFG_AO_GCPU_CG, "infra_gcpu",
		"axi_sel", 8),
	GATE_INFRA1(INFRACFG_AO_TRNG_CG, "infra_trng",
		"axi_sel", 9),
	GATE_INFRA1(INFRACFG_AO_AUXADC_CG, "infra_auxadc",
		"f_f26m_ck", 10),
	GATE_INFRA1(INFRACFG_AO_CPUM_CG, "infra_cpum",
		"axi_sel", 11),
	GATE_INFRA1(INFRACFG_AO_CCIF1_AP_CG, "infra_ccif1_ap",
		"axi_sel", 12),
	GATE_INFRA1(INFRACFG_AO_CCIF1_MD_CG, "infra_ccif1_md",
		"axi_sel", 13),
	GATE_INFRA1(INFRACFG_AO_AUXADC_MD_CG, "infra_auxadc_md",
		"f_f26m_ck", 14),
	GATE_INFRA1(INFRACFG_AO_MSDC1_SCK_CG, "infra_msdc1_sck",
		"msdc30_1_sel", 16),
	GATE_INFRA1(INFRACFG_AO_MSDC2_SCK_CG, "infra_msdc2_sck",
		"msdc30_2_sel", 17),
	GATE_INFRA1(INFRACFG_AO_AP_DMA_CG, "infra_apdma",
		"axi_sel", 18),
	GATE_INFRA1(INFRACFG_AO_XIU_CG, "infra_xiu",
		"axi_sel", 19),
	GATE_INFRA1(INFRACFG_AO_DEVICE_APC_CG, "infra_device_apc",
		"axi_sel", 20),
	GATE_INFRA1(INFRACFG_AO_CCIF_AP_CG, "infra_ccif_ap",
		"axi_sel", 23),
	GATE_INFRA1(INFRACFG_AO_DEBUGSYS_CG, "infra_debugsys",
		"axi_sel", 24),
	GATE_INFRA1(INFRACFG_AO_AUDIO_CG, "infra_audio",
		"axi_sel", 25),
	GATE_INFRA1(INFRACFG_AO_CCIF_MD_CG, "infra_ccif_md",
		"axi_sel", 26),
	GATE_INFRA1(INFRACFG_AO_DXCC_SEC_CORE_CG, "infra_dxcc_sec_core",
		"dxcc_sel", 27),
	GATE_INFRA1(INFRACFG_AO_DXCC_AO_CG, "infra_dxcc_ao",
		"dxcc_sel", 28),
	GATE_INFRA1(INFRACFG_AO_DEVMPU_BCLK_CG, "infra_devmpu_bclk",
		"axi_sel", 30),
	GATE_INFRA1(INFRACFG_AO_DRAMC_F26M_CG, "infra_dramc_f26m",
		"f_f26m_ck", 31),
	/* INFRA2 */
	GATE_INFRA2(INFRACFG_AO_IRTX_CG, "infra_irtx",
		"f_f26m_ck", 0),
	GATE_INFRA2(INFRACFG_AO_USB_CG, "infra_usb",
		"usb_top_sel", 1),
	GATE_INFRA2(INFRACFG_AO_DISP_PWM_CG, "infra_disppwm",
		"axi_sel", 2),
	GATE_INFRA2(INFRACFG_AO_CLDMA_BCLK_CK, "infra_cldma_bclk",
		"axi_sel", 3),
	GATE_INFRA2(INFRACFG_AO_AUDIO_26M_BCLK_CK,
		"infracfg_ao_audio_26m_bclk_ck", "f_f26m_ck", 4),
	GATE_INFRA2(INFRACFG_AO_SPI1_CG, "infra_spi1",
		"spi_sel", 6),
	GATE_INFRA2(INFRACFG_AO_I2C4_CG, "infra_i2c4",
		"i2c_sel", 7),
	GATE_INFRA2(INFRACFG_AO_MODEM_TEMP_SHARE_CG, "infra_md_tmp_share",
		"f_f26m_ck", 8),
	GATE_INFRA2(INFRACFG_AO_SPI2_CG, "infra_spi2",
		"spi_sel", 9),
	GATE_INFRA2(INFRACFG_AO_SPI3_CG, "infra_spi3",
		"spi_sel", 10),
	GATE_INFRA2(INFRACFG_AO_UNIPRO_SCK_CG, "infra_unipro_sck",
		"ssusb_top_xhci_sel", 11),
	GATE_INFRA2(INFRACFG_AO_UNIPRO_TICK_CG, "infra_unipro_tick",
		"fufs_sel", 12),
	GATE_INFRA2(INFRACFG_AO_UFS_MP_SAP_BCLK_CG, "infra_ufs_mp_sap_bck",
		"fufs_sel", 13),
	GATE_INFRA2(INFRACFG_AO_MD32_BCLK_CG, "infra_md32_bclk",
		"axi_sel", 14),
	GATE_INFRA2_FLAGS(INFRACFG_AO_SSPM_CG, "infra_sspm",
		"sspm_sel", 15, CLK_IS_CRITICAL),
	GATE_INFRA2(INFRACFG_AO_UNIPRO_MBIST_CG, "infra_unipro_mbist",
		"axi_sel", 16),
	GATE_INFRA2_FLAGS(INFRACFG_AO_SSPM_BUS_HCLK_CG, "infra_sspm_bus_hclk",
		"axi_sel", 17, CLK_IS_CRITICAL),
	GATE_INFRA2(INFRACFG_AO_I2C5_CG, "infra_i2c5",
		"i2c_sel", 18),
	GATE_INFRA2(INFRACFG_AO_I2C5_ARBITER_CG, "infra_i2c5_arbiter",
		"i2c_sel", 19),
	GATE_INFRA2(INFRACFG_AO_I2C5_IMM_CG, "infra_i2c5_imm",
		"i2c_sel", 20),
	GATE_INFRA2(INFRACFG_AO_I2C1_ARBITER_CG, "infra_i2c1_arbiter",
		"i2c_sel", 21),
	GATE_INFRA2(INFRACFG_AO_I2C1_IMM_CG, "infra_i2c1_imm",
		"i2c_sel", 22),
	GATE_INFRA2(INFRACFG_AO_I2C2_ARBITER_CG, "infra_i2c2_arbiter",
		"i2c_sel", 23),
	GATE_INFRA2(INFRACFG_AO_I2C2_IMM_CG, "infra_i2c2_imm",
		"i2c_sel", 24),
	GATE_INFRA2(INFRACFG_AO_SPI4_CG, "infra_spi4",
		"spi_sel", 25),
	GATE_INFRA2(INFRACFG_AO_SPI5_CG, "infra_spi5",
		"spi_sel", 26),
	GATE_INFRA2(INFRACFG_AO_CQ_DMA_CG, "infra_cqdma",
		"axi_sel", 27),
	GATE_INFRA2(INFRACFG_AO_UFS_CG, "infra_ufs",
		"fufs_sel", 28),
	GATE_INFRA2(INFRACFG_AO_AES_UFSFDE_CG, "infra_aes_ufsfde",
		"faes_ufsfde_sel", 29),
	GATE_INFRA2(INFRACFG_AO_UFS_TICK_CG, "infra_ufs_tick",
		"fufs_sel", 30),
	/* INFRA3 */
	GATE_INFRA3(INFRACFG_AO_MSDC0_SELF_CG, "infra_msdc0_self",
		"msdc50_0_sel", 0),
	GATE_INFRA3(INFRACFG_AO_MSDC1_SELF_CG, "infra_msdc1_self",
		"msdc50_0_sel", 1),
	GATE_INFRA3(INFRACFG_AO_MSDC2_SELF_CG, "infra_msdc2_self",
		"msdc50_0_sel", 2),
	GATE_INFRA3_FLAGS(INFRACFG_AO_SSPM_26M_SELF_CG, "infra_sspm_26m_self",
		"f_f26m_ck", 3, CLK_IS_CRITICAL),
	GATE_INFRA3_FLAGS(INFRACFG_AO_SSPM_32K_SELF_CG, "infra_sspm_32k_self",
		"f_f26m_ck", 4, CLK_IS_CRITICAL),
	GATE_INFRA3(INFRACFG_AO_UFS_AXI_CG, "infra_ufs_axi",
		"axi_sel", 5),
	GATE_INFRA3(INFRACFG_AO_I2C6_CG, "infra_i2c6",
		"i2c_sel", 6),
	GATE_INFRA3(INFRACFG_AO_AP_MSDC0_CG, "infra_ap_msdc0",
		"msdc50_hclk_sel", 7),
	GATE_INFRA3(INFRACFG_AO_MD_MSDC0_CG, "infra_md_msdc0",
		"msdc50_hclk_sel", 8),

	GATE_INFRA3(INFRACFG_AO_CCIF2_AP_CG, "infra_ccif2_ap",
		"axi_sel", 16),
	GATE_INFRA3(INFRACFG_AO_CCIF2_MD_CG, "infra_ccif2_md",
		"axi_sel", 17),
	GATE_INFRA3(INFRACFG_AO_CCIF3_AP_CG, "infra_ccif3_ap",
		"axi_sel", 18),
	GATE_INFRA3(INFRACFG_AO_CCIF3_MD_CG, "infra_ccif3_md",
		"axi_sel", 19),
	GATE_INFRA3(INFRACFG_AO_SEJ_F13M_CG, "infra_sej_f13m",
		"f_f26m_ck", 20),
	GATE_INFRA3(INFRACFG_AO_AES_BCLK_CG, "infra_aes_bclk",
		"axi_sel", 21),
	GATE_INFRA3(INFRACFG_AO_I2C7_CG, "infra_i2c7",
		"i2c_sel", 22),
	GATE_INFRA3(INFRACFG_AO_I2C8_CG, "infra_i2c8",
		"i2c_sel", 23),
	GATE_INFRA3(INFRACFG_AO_FBIST2FPC_CG, "infra_fbist2fpc",
		"msdc50_0_sel", 24),
};


static const struct mtk_gate_regs apmixed_cg_regs = {
	.set_ofs = 0x20,
	.clr_ofs = 0x20,
	.sta_ofs = 0x20,
};

#define GATE_APMIXED(_id, _name, _parent, _shift) {	\
		.id = _id,				\
		.name = _name,				\
		.parent_name = _parent,			\
		.regs = &apmixed_cg_regs,		\
		.shift = _shift,			\
		.ops = &mtk_clk_gate_ops_no_setclr_inv,	\
	}

#define GATE_APMIXED_FLAGS(_id, _name, _parent, _shift, _flags) \
	GATE_MTK_FLAGS(_id, _name, _parent, &apmixed_cg_regs, _shift, \
		&mtk_clk_gate_ops_no_setclr_inv, _flags)

static const struct mtk_gate apmixed_clks[]  = {
	/* AUDIO0 */
	GATE_APMIXED(APMIXED_SSUSB26M, "apmixed_ssusb26m", "f_f26m_ck",
		4),
	GATE_APMIXED_FLAGS(APMIXED_APPLL26M, "apmixed_appll26m", "f_f26m_ck",
		5, CLK_IS_CRITICAL),
	GATE_APMIXED(APMIXED_MIPIC0_26M, "apmixed_mipic026m", "f_f26m_ck",
		6),
	GATE_APMIXED(APMIXED_MDPLLGP26M, "apmixed_mdpll26m", "f_f26m_ck",
		7),
	GATE_APMIXED(APMIXED_MMSYS_F26M, "apmixed_mmsys26m", "f_f26m_ck",
		8),
	GATE_APMIXED(APMIXED_UFS26M, "apmixed_ufs26m", "f_f26m_ck",
		9),
	GATE_APMIXED(APMIXED_MIPIC1_26M, "apmixed_mipic126m", "f_f26m_ck",
		11),
	GATE_APMIXED(APMIXED_MEMPLL26M, "apmixed_mempll26m", "f_f26m_ck",
		13),
	GATE_APMIXED(APMIXED_CLKSQ_LVPLL_26M, "apmixed_lvpll26m", "f_f26m_ck",
		14),
	GATE_APMIXED(APMIXED_MIPID0_26M, "apmixed_mipid026m", "f_f26m_ck",
		16),
	GATE_APMIXED(APMIXED_MIPID1_26M, "apmixed_mipid126m", "f_f26m_ck",
		17),
};


static void __init mtk_topckgen_init(struct device_node *node)
{
	struct clk_hw_onecell_data *clk_data;
	void __iomem *base;
	int r;

	base = of_iomap(node, 0);
	if (!base) {
		pr_notice("%s(): ioremap failed\n", __func__);
		return;
	}

	clk_data = mtk_alloc_clk_data(TOP_NR_CLK);

	mtk_clk_register_fixed_clks(fixed_clks,
		ARRAY_SIZE(fixed_clks), clk_data);

	mtk_clk_register_factors(top_divs, ARRAY_SIZE(top_divs), clk_data);

	mtk_clk_register_muxes(NULL, top_muxes, ARRAY_SIZE(top_muxes), node,
			       &mt6771_clk_lock, clk_data);
	r = of_clk_add_hw_provider(node, of_clk_hw_onecell_get, clk_data);

	if (r) {
		pr_notice("%s(): could not register clock provider: %d\n",
			__func__, r);
		mtk_free_clk_data(clk_data);
	}
	cksys_base = base;

	clk_writel(CLK_CFG_20_SET, 0x00030000);

	clk_writel(CLK_SCP_CFG_0, clk_readl(CLK_SCP_CFG_0) | 0x3FF);
	clk_writel(CLK_SCP_CFG_1, clk_readl(CLK_SCP_CFG_1) | 0x11);

	clk_writel(cksys_base + CK_CFG_1_CLR, 0x80808080);
	clk_writel(cksys_base + CK_CFG_1_SET, 0x80808080);

	clk_writel(cksys_base + CK_CFG_2_CLR, 0x00008000);
	clk_writel(cksys_base + CK_CFG_2_SET, 0x00008000);

	clk_writel(cksys_base + CK_CFG_3_CLR, 0x00808080);
	clk_writel(cksys_base + CK_CFG_3_SET, 0x00808080);

	clk_writel(cksys_base + CK_CFG_4_CLR, 0x80808080);
	clk_writel(cksys_base + CK_CFG_4_SET, 0x80808080);

	clk_writel(cksys_base + CK_CFG_6_CLR, 0x00800080);
	clk_writel(cksys_base + CK_CFG_6_SET, 0x00800080);

	clk_writel(cksys_base + CK_CFG_7_CLR, 0x00808000);
	clk_writel(cksys_base + CK_CFG_7_SET, 0x00808000);

	clk_writel(cksys_base + CK_CFG_8_CLR, 0x00008000);
	clk_writel(cksys_base + CK_CFG_8_SET, 0x00008000);

	clk_writel(cksys_base + CK_CFG_9_CLR, 0x80000000);
	clk_writel(cksys_base + CK_CFG_9_SET, 0x80000000);
}
CLK_OF_DECLARE_DRIVER(mtk_topckgen, "mediatek,topckgen", mtk_topckgen_init);

static void __init mtk_infracfg_ao_init(struct device_node *node)
{
	struct clk_hw_onecell_data *clk_data;
	void __iomem *base;
	int r;

	base = of_iomap(node, 0);
	if (!base) {
		pr_notice("%s(): ioremap failed\n", __func__);
		return;
	}

	clk_data = mtk_alloc_clk_data(INFRACFG_AO_NR_CLK);

	mtk_clk_register_gates(NULL, node, infra_clks,
		ARRAY_SIZE(infra_clks), clk_data);

	r = of_clk_add_hw_provider(node, of_clk_hw_onecell_get, clk_data);

	if (r) {
		pr_notice("%s(): could not register clock provider: %d\n",
			__func__, r);
		mtk_free_clk_data(clk_data);
	}
	infracfg_base = base;
	clk_writel(INFRA_TOPAXI_SI0_CTL, clk_readl(INFRA_TOPAXI_SI0_CTL) | 0x2);
	pr_err("%s: infra mfg debug: %08x\n",
			__func__, clk_readl(INFRA_TOPAXI_SI0_CTL));
	/*mtk_clk_enable_critical();*/
#if 0/*MT_CCF_BRINGUP*/
#else
	clk_writel(INFRA_PDN_SET0, INFRA_CG0);
	clk_writel(INFRA_PDN_SET1, INFRA_CG1);
	clk_writel(INFRA_PDN_SET2, INFRA_CG2);
	clk_writel(INFRA_PDN_SET3, INFRA_CG3);
#endif
}
CLK_OF_DECLARE_DRIVER(mtk_infracfg_ao, "mediatek,infracfg_ao",
		mtk_infracfg_ao_init);

/* FIXME: modify FMAX */
#define MT6771_PLL_FMAX		(3800UL * MHZ)
#define MT6771_PLL_FMIN		(1500UL * MHZ)

#define PLL_B(_id, _name, _reg, _pwr_reg, _en_mask, _flags, \
			_rst_bar_mask, _pcwbits, _pcwibits, _pd_reg, _pd_shift, \
			_tuner_reg, _tuner_en_reg, _tuner_en_bit, _pcw_reg, \
			_pcw_shift, _pcw_chg_reg, _div_table) { \
		.id = _id, \
		.name = _name, \
		.reg = _reg, \
		.pwr_reg = _pwr_reg, \
		.en_mask = _en_mask, \
		.flags = _flags, \
		.rst_bar_mask = _rst_bar_mask, \
		.fmax = MT6771_PLL_FMAX, \
		.fmin = MT6771_PLL_FMIN, \
		.pcwbits = _pcwbits, \
		.pcwibits = _pcwibits, \
		.pd_reg = _pd_reg, \
		.pd_shift = _pd_shift, \
		.tuner_reg = _tuner_reg, \
		.tuner_en_reg = _tuner_en_reg, \
		.tuner_en_bit = _tuner_en_bit, \
		.pcw_reg = _pcw_reg, \
		.pcw_shift = _pcw_shift, \
		.pcw_chg_reg = _pcw_chg_reg, \
		.div_table = _div_table, \
	}

#define PLL(_id, _name, _reg, _pwr_reg, _en_mask, _flags, \
			_rst_bar_mask, _pcwbits, _pcwibits, _pd_reg, _pd_shift, \
			_tuner_reg, _tuner_en_reg, _tuner_en_bit, _pcw_reg, \
			_pcw_shift, _pcw_chg_reg) \
		PLL_B(_id, _name, _reg, _pwr_reg, _en_mask, _flags, \
			_rst_bar_mask, _pcwbits, _pcwibits, _pd_reg, _pd_shift, \
			_tuner_reg, _tuner_en_reg, _tuner_en_bit, _pcw_reg, \
			_pcw_shift, _pcw_chg_reg, NULL)
static const struct mtk_pll_data plls[] = {
	PLL(APMIXED_MAINPLL, "mainpll", 0x0220, 0x022C, 0x00000001,
	    HAVE_RST_BAR, BIT(24), 22, 8, 0x0224, 24, 0, 0, 0, 0x0224, 0, 0),
	PLL(APMIXED_UNIV2PLL, "univ2pll", 0x0230, 0x023C, 0x00000001,
	    HAVE_RST_BAR, BIT(24), 22, 8, 0x0234, 24, 0, 0, 0, 0x0234, 0, 0),
	PLL(APMIXED_MFGPLL, "mfgpll", 0x0240, 0x024C, 0x00000001, 0, 0,
	    22, 8, 0x0244, 24, 0, 0, 0, 0x0244, 0, 0),
	PLL(APMIXED_MSDCPLL, "msdcpll", 0x0250, 0x025C, 0x00000001, 0, 0,
	    22, 8, 0x0254, 24, 0, 0, 0, 0x0254, 0, 0),
	PLL(APMIXED_TVDPLL, "tvdpll", 0x0260, 0x026C, 0x00000001, 0, 0,
	    22, 8, 0x0264, 24, 0, 0, 0, 0x0264, 0, 0),
	PLL(APMIXED_MMPLL, "mmpll", 0x0270, 0x027C, 0x00000001,
	    HAVE_RST_BAR, BIT(23), 22, 8, 0x0274, 24, 0, 0, 0, 0x0274, 0, 0),
	PLL(APMIXED_APLL1, "apll1", 0x02A0, 0x02B0, 0x00000001, 0, 0,
	    32, 8, 0x02A0, 1, 0, 0, 0, 0x02A4, 0, 0x02A0),
	PLL(APMIXED_APLL2, "apll2", 0x02b4, 0x02c4, 0x00000001, 0, 0,
	    32, 8, 0x02b4, 1, 0, 0, 0, 0x02b8, 0, 0x02b4),
};

static void __init mtk_apmixedsys_init(struct device_node *node)
{
	struct clk_hw_onecell_data *clk_data;
	void __iomem *base;
	int r;

	base = of_iomap(node, 0);
	if (!base) {
		pr_notice("%s(): ioremap failed\n", __func__);
		return;
	}

	clk_data = mtk_alloc_clk_data(APMIXED_NR_CLK);

	/* FIXME: add code for APMIXEDSYS */
	mtk_clk_register_plls(node, plls, ARRAY_SIZE(plls), clk_data);
	mtk_clk_register_gates(NULL, node, apmixed_clks,
		ARRAY_SIZE(apmixed_clks), clk_data);
	r = of_clk_add_hw_provider(node, of_clk_hw_onecell_get, clk_data);

	if (r) {
		pr_notice("%s(): could not register clock provider: %d\n",
			__func__, r);
		mtk_free_clk_data(clk_data);
	}
	apmixed_base = base;
	/* ARMPLL4, MPLL, CCIPLL, EMIPLL, MAINPLL */
	/*clk_writel(AP_PLL_CON3, clk_readl(AP_PLL_CON3) & 0xee2b8ae2);*/
	/*clk_writel(AP_PLL_CON4, clk_readl(AP_PLL_CON4) & 0xee2b8ae2);*/
	/* MPLL, CCIPLL, MAINPLL, TDCLKSQ, CLKSQ1 */
	clk_writel(AP_PLL_CON3, clk_readl(AP_PLL_CON3) & 0x007d5550);
	clk_writel(AP_PLL_CON4, clk_readl(AP_PLL_CON4) & 0x7f5);
	/* [17] = 0 */
	clk_writel(AP_PLL_CON6, clk_readl(AP_PLL_CON6) & 0xfffdffff);
	#if 0 /* race condition access */
	/*[4]SSUSB26M, [11][6]MIPIC camera, [8] mm26m*/
	clk_writel(AP_PLL_CON8, clk_readl(AP_PLL_CON8) & 0xfffff6af);
	#endif

#if 0
/*MMPLL*/
	clk_clrl(MMPLL_CON0, PLL_EN);
	clk_setl(MMPLL_PWR_CON0, PLL_ISO_EN);
	clk_clrl(MMPLL_PWR_CON0, PLL_PWR_ON);
/*MSDCPLL*/
	clk_clrl(MSDCPLL_CON0, PLL_EN);
	clk_setl(MSDCPLL_PWR_CON0, PLL_ISO_EN);
	clk_clrl(MSDCPLL_PWR_CON0, PLL_PWR_ON);
/*MFGPLL*/
	clk_clrl(MFGPLL_CON0, PLL_EN);
	clk_setl(MFGPLL_PWR_CON0, PLL_ISO_EN);
	clk_clrl(MFGPLL_PWR_CON0, PLL_PWR_ON);
#endif
/*UNIVPLL*/
	clk_clrl(UNIVPLL_CON0, PLL_EN);
	clk_setl(UNIVPLL_PWR_CON0, PLL_ISO_EN);
	clk_clrl(UNIVPLL_PWR_CON0, PLL_PWR_ON);
/*TVDPLL*/
	clk_clrl(TVDPLL_CON0, PLL_EN);
	clk_setl(TVDPLL_PWR_CON0, PLL_ISO_EN);
	clk_clrl(TVDPLL_PWR_CON0, PLL_PWR_ON);
/*APLL1*/
	clk_clrl(APLL1_CON0, PLL_EN);
	clk_setl(APLL1_PWR_CON0, PLL_ISO_EN);
	clk_clrl(APLL1_PWR_CON0, PLL_PWR_ON);
/*APLL2*/
	clk_clrl(APLL2_CON0, PLL_EN);
	clk_setl(APLL2_PWR_CON0, PLL_ISO_EN);
	clk_clrl(APLL2_PWR_CON0, PLL_PWR_ON);
}
CLK_OF_DECLARE_DRIVER(mtk_apmixedsys, "mediatek,apmixed",
		mtk_apmixedsys_init);

/* -------------------------------------------------------------------------
 * Camera / Image subsystem gate clocks (Step 1 bring-up draft)
 * Ported from vendor 4.14 drivers/clk/mediatek/clk-mt6771.c
 * (cam_clks / img_clks / mtk_camsys_init / mtk_imgsys_init).
 * Notes:
 *  - 6.12 uses clk_hw_onecell_data + of_clk_add_hw_provider.
 *  - 4.14 marked LARB/SENINF/CAMSV/CCU gates as "dummy" ops; upstream 6.12
 *    has no mtk_clk_gate_ops_dummy, so all gates use setclr ops here.
 *  - scpsys (SCP_SYS_DIS/ISP/CAM) is NOT provided by this patch; it is
 *    still required by seninf/imgsensor (SCP_SYS_DIS/SCP_SYS_CAM) and will
 *    be added by a separate clk-mt6771-pg/scpsys port.
 * ------------------------------------------------------------------------- */
static const struct mtk_gate_regs cam_cg_regs = {
	.sta_ofs = 0x0,
	.clr_ofs = 0x8,
	.set_ofs = 0x4,
};

#define GATE_CAM(_id, _name, _parent, _shift) {		\
		.id = _id,					\
		.name = _name,					\
		.parent_name = _parent,				\
		.regs = &cam_cg_regs,				\
		.shift = _shift,				\
		.ops = &mtk_clk_gate_ops_setclr,		\
	}

static const struct mtk_gate cam_clks[] = {
	GATE_CAM(CAMSYS_LARB6_CGPDN, "camsys_larb6", "cam_sel", 0),
	GATE_CAM(CAMSYS_DFP_VAD_CGPDN, "camsys_dfp_vad", "cam_sel", 1),
	GATE_CAM(CAMSYS_LARB3_CGPDN, "camsys_larb3", "cam_sel", 2),
	GATE_CAM(CAMSYS_CAM_CGPDN, "camsys_cam", "cam_sel", 6),
	GATE_CAM(CAMSYS_CAMTG_CGPDN, "camsys_camtg", "cam_sel", 7),
	GATE_CAM(CAMSYS_SENINF_CGPDN, "camsys_seninf", "cam_sel", 8),
	GATE_CAM(CAMSYS_CAMSV0_CGPDN, "camsys_camsv0", "cam_sel", 9),
	GATE_CAM(CAMSYS_CAMSV1_CGPDN, "camsys_camsv1", "cam_sel", 10),
	GATE_CAM(CAMSYS_CAMSV2_CGPDN, "camsys_camsv2", "cam_sel", 11),
	GATE_CAM(CAMSYS_CCU_CGPDN, "camsys_ccu", "cam_sel", 12),
};

static void __init mtk_camsys_init(struct device_node *node)
{
	struct clk_hw_onecell_data *clk_data;
	void __iomem *base;
	int r;

	base = of_iomap(node, 0);
	if (!base) {
		pr_notice("%s(): ioremap failed\n", __func__);
		return;
	}
	clk_data = mtk_alloc_clk_data(CAMSYS_NR_CLK);
	if (!clk_data)
		return;

	mtk_clk_register_gates(NULL, node, cam_clks, ARRAY_SIZE(cam_clks),
			       clk_data);

	r = of_clk_add_hw_provider(node, of_clk_hw_onecell_get, clk_data);
	if (r) {
		pr_notice("%s(): could not register clock provider: %d\n",
			  __func__, r);
		mtk_free_clk_data(clk_data);
		return;
	}

	/* mirror vendor init: enable all camera gates (CAMSYS_CG = 0x1FFF) */
	clk_writel(base + 0x4, 0x1fff);
}
CLK_OF_DECLARE_DRIVER(mtk_camsys, "mediatek,camsys", mtk_camsys_init);

static const struct mtk_gate_regs img_cg_regs = {
	.sta_ofs = 0x0,
	.clr_ofs = 0x8,
	.set_ofs = 0x4,
};

#define GATE_IMG(_id, _name, _parent, _shift) {		\
		.id = _id,					\
		.name = _name,					\
		.parent_name = _parent,				\
		.regs = &img_cg_regs,				\
		.shift = _shift,				\
		.ops = &mtk_clk_gate_ops_setclr,		\
	}

static const struct mtk_gate img_clks[] = {
	GATE_IMG(IMG_LARB5, "imgsys_larb5", "img_sel", 0),
	GATE_IMG(IMG_LARB2, "imgsys_larb2", "img_sel", 1),
	GATE_IMG(IMG_DIP, "imgsys_dip", "img_sel", 2),
	GATE_IMG(IMG_FDVT, "imgsys_fdvt", "img_sel", 3),
	GATE_IMG(IMG_DPE, "imgsys_dpe", "img_sel", 4),
	GATE_IMG(IMG_RSC, "imgsys_rsc", "img_sel", 5),
	GATE_IMG(IMG_MFB, "imgsys_mfb", "img_sel", 6),
	GATE_IMG(IMG_WPE_A, "imgsys_wpe_a", "img_sel", 7),
	GATE_IMG(IMG_WPE_B, "imgsys_wpe_b", "img_sel", 8),
	GATE_IMG(IMG_OWE, "imgsys_owe", "img_sel", 9),
};

static void __init mtk_imgsys_init(struct device_node *node)
{
	struct clk_hw_onecell_data *clk_data;
	void __iomem *base;
	int r;

	base = of_iomap(node, 0);
	if (!base) {
		pr_notice("%s(): ioremap failed\n", __func__);
		return;
	}
	clk_data = mtk_alloc_clk_data(IMG_NR_CLK);
	if (!clk_data)
		return;

	mtk_clk_register_gates(NULL, node, img_clks, ARRAY_SIZE(img_clks),
			       clk_data);

	r = of_clk_add_hw_provider(node, of_clk_hw_onecell_get, clk_data);
	if (r) {
		pr_notice("%s(): could not register clock provider: %d\n",
			  __func__, r);
		mtk_free_clk_data(clk_data);
		return;
	}

	/* mirror vendor init: enable all image gates (IMG_CG = 0x3FF) */
	clk_writel(base + 0x4, 0x3ff);
}
CLK_OF_DECLARE_DRIVER(mtk_imgsys, "mediatek,imgsys", mtk_imgsys_init);
