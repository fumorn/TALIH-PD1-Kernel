// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal MT6358 PMIC thermal zone driver for MT6771 / TALIH-PD1.
 *
 * DRAFT ONLY - not compiled/built on device yet.
 *
 * Reads the PMIC AUXADC CHIP_TEMP channel via the upstream mt6359-auxadc
 * IIO provider:
 *   io-channels = <&pmic_auxadc 3>; // index 3 in mt6358_auxadc_channels = chip_temp
 *   io-channel-names = "chip_temp";
 *
 * Raw code is 12-bit, ratio 1:1, 1800 mV full scale:
 *   Vbe(mV) = raw * 1800 / 4096
 * The MT6358 eFuse calibration formula is ported from 4.14
 * drivers/misc/mediatek/thermal/mt6771/src/mtk_pmic_efuse.c:
 *   factor=1681, slope1=1e6, slope2=-(1681 +/- o_slope),
 *   Vbe_t=-((o_vts*1800)/4096)*1000,
 *   intercept=(Vbe_t*1000)/-(1681 +/- o_slope*10)+degc*500,
 *   T(mC)=intercept+(slope1*Vbe_mV)/slope2.
 *
 * Registered as a single thermal zone "mtktspmic" polled every 5 s.
 * CPU/GPU thermal zones (mtk_tc.c / mtk_thermal_ipi.c) are NOT covered.
 */
#include <linux/err.h>
#include <linux/iio/consumer.h>
#include <linux/kernel.h>
#include <linux/math64.h>
#include <linux/bits.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/thermal.h>

#define DRV_NAME "mt6358-thermal"
#define TZ_NAME "mtktspmic"
#define TZ_POLL_MS 5000
#define CHIP_TEMP_BITS 12
#define AUXADC_FULL_MV 1800
#define TEMP_INIT_MC 25000
#define TEMP_MIN_MC (-40000)
#define TEMP_MAX_MC 150000

/* MT6358 AUXADC_DIG_3_ELR8/9/10 (PMIC base offset 0x11ce/0x11d0/0x11d2) */
#define MT6358_AUXADC_ELR8 0x11ce
#define MT6358_AUXADC_ELR9 0x11d0
#define MT6358_AUXADC_ELR10 0x11d2

struct mt6358_thermal {
	struct device *dev;
	struct iio_channel *chip_temp;
	struct regmap *regmap;
	struct thermal_zone_device *tz;
	int slope1;
	int slope2;
	int intercept;
	int last_temp;
};

static void mt6358_thermal_calibrate(struct mt6358_thermal *t)
{
	u32 elr8 = 0, elr9 = 0, elr10 = 0;
	s64 vbe_t;
	int degc = 50, o_vts = 1600, o_slope = 0, slope_sign = 0;
	bool use_efuse = false;

	if (t->regmap &&
	    !regmap_read(t->regmap, MT6358_AUXADC_ELR8, &elr8) &&
	    !regmap_read(t->regmap, MT6358_AUXADC_ELR9, &elr9) &&
	    !regmap_read(t->regmap, MT6358_AUXADC_ELR10, &elr10)) {
		if ((elr8 >> 8) & 0x1) {
			use_efuse = true;
			degc = elr8 & 0x3f;
			o_vts = elr9 & 0x1fff;
			o_slope = elr10 & 0x3f;
			slope_sign = (elr10 >> 8) & 0x1;
		}
	}

	/* Same sanity workaround as 4.14 mtk_pmic_efuse.c */
	if (degc < 38 || degc > 60)
		degc = 53;

	t->slope1 = 100 * 1000 * 10;
	t->slope2 = slope_sign ? -(1681 - o_slope) : -(1681 + o_slope);

	vbe_t = -div_s64((s64)o_vts * 1800, 4096) * 1000;
	if (slope_sign)
		t->intercept = (int)div_s64(vbe_t * 1000,
					    -(1681 - o_slope * 10));
	else
		t->intercept = (int)div_s64(vbe_t * 1000,
					    -(1681 + o_slope * 10));
	t->intercept += degc * 500;

	dev_info(t->dev,
		 "calibration: %s degc=%d o_vts=%d o_slope=%d sign=%d slope2=%d intercept=%d\n",
		 use_efuse ? "efuse" : "default", degc, o_vts, o_slope,
		 slope_sign, t->slope2, t->intercept);
}

static int mt6358_thermal_get_temp(struct thermal_zone_device *tz, int *temp)
{
	struct mt6358_thermal *t = thermal_zone_device_priv(tz);
	s64 mv, val;
	int raw, ret;

	ret = iio_read_channel_raw(t->chip_temp, &raw);
	if (ret) {
		dev_dbg_ratelimited(t->dev, "CHIP_TEMP read failed: %d\n", ret);
		*temp = t->last_temp;
		return 0;
	}

	raw &= BIT(CHIP_TEMP_BITS) - 1;
	if (!raw) {
		*temp = t->last_temp;
		return 0;
	}

	mv = div_s64((s64)raw * AUXADC_FULL_MV, 1 << CHIP_TEMP_BITS);
	val = t->intercept + div_s64((s64)t->slope1 * mv, t->slope2);

	if (val < TEMP_MIN_MC || val > TEMP_MAX_MC) {
		dev_dbg_ratelimited(t->dev,
				    "CHIP_TEMP out of range: raw=%d val=%lld\n",
				    raw, val);
		*temp = t->last_temp;
		return 0;
	}

	t->last_temp = (int)val;
	*temp = t->last_temp;
	return 0;
}

static const struct thermal_zone_device_ops mt6358_thermal_ops = {
	.get_temp = mt6358_thermal_get_temp,
};

static int mt6358_thermal_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mt6358_thermal *t;
	struct thermal_zone_device *tz;
	int ret;

	t = devm_kzalloc(dev, sizeof(*t), GFP_KERNEL);
	if (!t)
		return -ENOMEM;

	t->dev = dev;
	t->last_temp = TEMP_INIT_MC;

	t->chip_temp = devm_iio_channel_get(dev, "chip_temp");
	if (IS_ERR(t->chip_temp))
		return dev_err_probe(dev, PTR_ERR(t->chip_temp),
				     "failed to get chip_temp IIO channel\n");

	if (dev->parent) {
		t->regmap = dev_get_regmap(dev->parent, NULL);
		if (!t->regmap && dev->parent->parent)
			t->regmap = dev_get_regmap(dev->parent->parent, NULL);
	}
	if (!t->regmap)
		dev_warn(dev, "no PMIC regmap; using default calibration\n");

	mt6358_thermal_calibrate(t);

	tz = thermal_zone_device_register_with_trips(TZ_NAME, NULL, 0, t,
						     &mt6358_thermal_ops,
						     NULL, 0, TZ_POLL_MS);
	if (IS_ERR(tz))
		return dev_err_probe(dev, PTR_ERR(tz),
				     "failed to register thermal zone\n");

	ret = thermal_zone_device_enable(tz);
	if (ret) {
		thermal_zone_device_unregister(tz);
		return dev_err_probe(dev, ret, "failed to enable thermal zone\n");
	}

	t->tz = tz;
	platform_set_drvdata(pdev, t);
	dev_info(dev, "registered thermal zone %s (poll %d ms)\n",
		 TZ_NAME, TZ_POLL_MS);
	return 0;
}

static void mt6358_thermal_remove(struct platform_device *pdev)
{
	struct mt6358_thermal *t = platform_get_drvdata(pdev);

	thermal_zone_device_unregister(t->tz);
}

static const struct of_device_id mt6358_thermal_of_match[] = {
	{ .compatible = "mediatek,mt6358-thermal" },
	{ },
};
MODULE_DEVICE_TABLE(of, mt6358_thermal_of_match);

static struct platform_driver mt6358_thermal_driver = {
	.driver = {
		.name = DRV_NAME,
		.of_match_table = mt6358_thermal_of_match,
	},
	.probe = mt6358_thermal_probe,
	.remove = mt6358_thermal_remove,
};
module_platform_driver(mt6358_thermal_driver);

MODULE_DESCRIPTION("MT6358 PMIC CHIP_TEMP thermal zone (draft)");
MODULE_LICENSE("GPL");
