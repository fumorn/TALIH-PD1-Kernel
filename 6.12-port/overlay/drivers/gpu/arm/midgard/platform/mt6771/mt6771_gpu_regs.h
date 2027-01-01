/* SPDX-License-Identifier: GPL-2.0 */
/*
 * MT6771 (Helio P60) GPU power/clock register constants.
 * Derived from the 4.14 MTK driver and the 6.12 CI overlay DTS.
 * Only the GPU/2D power and MFG clock path is listed.
 */
#ifndef __MT6771_GPU_REGS_H__
#define __MT6771_GPU_REGS_H__

/* Base addresses are also described by the overlay DTS nodes. */
#define MT6771_MFG_BASE			0x13000000UL
#define MT6771_GPU_BASE			0x13040000UL
#define MT6771_TOPCKGEN_BASE		0x10000000UL
#define MT6771_SPM_BASE			0x10006000UL
#define MT6771_INFRACFG_AO_BASE		0x10001000UL
#define MT6771_APMIXED_BASE		0x1000c000UL

/* MFG configuration block: MFG_CG_CON/SET/CLR, 0x13000000. */
#define MT6771_MFG_CG_CON		0x0000
#define MT6771_MFG_CG_SET		0x0004
#define MT6771_MFG_CG_CLR		0x0008
#define MT6771_MFG_CG_BG3D		(1U << 0)

/* MFG timestamp and debug/idle registers. */
#define MT6771_MFG_TIMESTAMP		0x0130
#define MT6771_MFG_DEBUG_SEL		0x0180
#define MT6771_MFG_DEBUG_LATCH		0x0184
#define MT6771_MFG_DEBUG_TOP		0x0188
#define MT6771_MFG_DEBUG_ASYNC		0x018c
#define MT6771_MFG_QCHANNEL_CON		0x00b4

/*
 * TOPCKGEN fields used by the MFG root mux.
 * TOP_MUX_MFG: shift 0, width 2, gate bit 7, update in
 * CLK_CFG_UPDATE bit 8. Parents: 0=clk26m, 1=mfgpll_ck,
 * 2=univpll_d3, 3=syspll_d3.
 */
#define MT6771_CK_CFG_2			0x0060
#define MT6771_CK_CFG_2_SET		0x0064
#define MT6771_CK_CFG_2_CLR		0x0068
#define MT6771_CLK_CFG_UPDATE		0x0004
#define MT6771_MFG_MUX_MASK		0x3U
#define MT6771_MFG_MUX_GATE		(1U << 7)
#define MT6771_MFG_MUX_UPDATE		(1U << 8)

/* SPM power status and MFG-domain control registers. */
#define MT6771_SPM_PWR_STATUS		0x0180
#define MT6771_SPM_PWR_STATUS_2ND	0x0184
#define MT6771_SPM_MFG_CORE1_PWR_CON	0x0310
#define MT6771_SPM_MFG_ASYNC_PWR_CON	0x0334
#define MT6771_SPM_MFG_PWR_CON		0x0338
#define MT6771_SPM_MFG_2D_PWR_CON	0x0348
#define MT6771_SPM_MFG_CORE0_PWR_CON	0x034c

#define MT6771_MFG_PWR_STA		(1U << 4)
#define MT6771_MFG_CORE0_PWR_STA	(1U << 7)
#define MT6771_MFG_CORE1_PWR_STA	(1U << 20)
#define MT6771_MFG_2D_PWR_STA		(1U << 22)
#define MT6771_MFG_ASYNC_PWR_STA	(1U << 23)
/* All five MFG-related domains: 0x00d00090. */
#define MT6771_MFG_ALL_PWR_STA		(MT6771_MFG_PWR_STA | \
					 MT6771_MFG_CORE0_PWR_STA | \
					 MT6771_MFG_CORE1_PWR_STA | \
					 MT6771_MFG_2D_PWR_STA | \
					 MT6771_MFG_ASYNC_PWR_STA)

#define MT6771_PWR_RST_B		(1U << 0)
#define MT6771_PWR_ISO			(1U << 1)
#define MT6771_PWR_ON			(1U << 2)
#define MT6771_PWR_ON_2ND		(1U << 3)
#define MT6771_PWR_CLK_DIS		(1U << 4)
#define MT6771_PWR_SRAM_PDN		(1U << 8)
#define MT6771_PWR_SRAM_PDN_ACK		(1U << 12)

/* INFRA_TOPAXI protection used around MFG_2D power transitions. */
#define MT6771_INFRA_TOPAXI_PROTECTEN_1		0x0250
#define MT6771_INFRA_TOPAXI_PROTECTEN_STA1_1	0x0258
#define MT6771_INFRA_TOPAXI_PROTECTEN_CLR	0x02a4
#define MT6771_INFRA_TOPAXI_PROTECTEN_1_CLR	0x02ac
#define MT6771_MFG_PROT_STEP1_0_MASK		((1U << 19) | (1U << 20) | (1U << 21))
#define MT6771_MFG_PROT_STEP2_0_MASK		((1U << 21) | (1U << 22))

/* APMIXED MFGPLL registers: optional next step, not used by the helper. */
#define MT6771_MFGPLL_CON0		0x0240
#define MT6771_MFGPLL_CON1		0x0244
#define MT6771_MFGPLL_PWR_CON0		0x024c

#endif /* __MT6771_GPU_REGS_H__ */
