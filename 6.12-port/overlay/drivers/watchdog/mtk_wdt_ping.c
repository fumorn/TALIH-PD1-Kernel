// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal MT6771 AP watchdog pinger for the stage-2 kernel.
 *
 * The preloader/LK leaves TOPRGU WDT enabled and the minimal 6.12
 * config has no MediaTek watchdog driver, so the AP resets with
 * boot reason BR_WDT_BY_PASS_PWK.  Kick the WDT from a delayed work
 * until the full vendor watchdog driver is ported.
 */
#include <linux/init.h>
#include <linux/io.h>
#include <linux/printk.h>
#include <linux/jiffies.h>
#include <linux/workqueue.h>

#define MTK_WDT_BASE		0x10007000
#define MTK_WDT_MODE		0x0000
#define MTK_WDT_LENGTH		0x0004
#define MTK_WDT_RESTART		0x0008
#define MTK_WDT_STATUS		0x000c
#define MTK_WDT_INTERVAL	0x0010
#define MTK_WDT_RESTART_KEY	0x1971
#define MTK_WDT_MODE_EN		(1U << 0)
#define MTK_WDT_MODE_IRQ_EN	(1U << 3)
#define MTK_WDT_MODE_AUTO_START	(1U << 4)
#define MTK_WDT_MODE_DUAL_EN	(1U << 6)
#define MTK_WDT_MODE_KEY	0x22000000U

static void __iomem *mtk_wdt_base;
static struct delayed_work mtk_wdt_ping_work;

static void mtk_wdt_ping_now(void)
{
	writel(MTK_WDT_RESTART_KEY, mtk_wdt_base + MTK_WDT_RESTART);
	/* Flush the posted write before rescheduling. */
	(void)readl(mtk_wdt_base + MTK_WDT_RESTART);
}

static void mtk_wdt_ping_work_fn(struct work_struct *work)
{
	mtk_wdt_ping_now();
	schedule_delayed_work(&mtk_wdt_ping_work, msecs_to_jiffies(500));
}

/*
 * The preloader/LK leaves TOPRGU WDT running with a ~30s timeout.  The 4.14
 * vendor driver disables it in probe (mtk_wdt_stop); do the same here so the
 * kernel is not reset silently after 30 seconds of uptime.  WDT_MODE writes
 * must carry WDT_MODE_KEY, and writing WDT_MODE clears WDT_STATUS.
 */
static void mtk_wdt_disable(void)
{
	u32 reg;

	reg = readl(mtk_wdt_base + MTK_WDT_MODE);
	reg &= ~(MTK_WDT_MODE_EN | MTK_WDT_MODE_IRQ_EN |
		 MTK_WDT_MODE_AUTO_START | MTK_WDT_MODE_DUAL_EN);
	reg |= MTK_WDT_MODE_KEY;
	writel(reg, mtk_wdt_base + MTK_WDT_MODE);
	(void)readl(mtk_wdt_base + MTK_WDT_MODE);
}

static int __init mtk_wdt_ping_early(void)
{
	mtk_wdt_base = ioremap(MTK_WDT_BASE, 0x1000);
	if (!mtk_wdt_base)
		return -ENOMEM;
	mtk_wdt_ping_now();
	return 0;
}
arch_initcall(mtk_wdt_ping_early);

static int __init mtk_wdt_ping_init(void)
{
	if (!mtk_wdt_base)
		mtk_wdt_base = ioremap(MTK_WDT_BASE, 0x1000);
	if (!mtk_wdt_base)
		return -ENOMEM;
	mtk_wdt_ping_now();

	pr_info("mtk_wdt_ping: mode=%08x length=%08x status=%08x interval=%08x\n",
		readl(mtk_wdt_base + MTK_WDT_MODE),
		readl(mtk_wdt_base + MTK_WDT_LENGTH),
		readl(mtk_wdt_base + MTK_WDT_STATUS),
		readl(mtk_wdt_base + MTK_WDT_INTERVAL));

	mtk_wdt_disable();
	pr_info("mtk_wdt_ping: disabled, mode now=%08x\n",
		readl(mtk_wdt_base + MTK_WDT_MODE));

	INIT_DELAYED_WORK(&mtk_wdt_ping_work, mtk_wdt_ping_work_fn);
	schedule_delayed_work(&mtk_wdt_ping_work, msecs_to_jiffies(500));
	return 0;
}
device_initcall(mtk_wdt_ping_init);
