// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal MT6358 battery power_supply driver for MT6771 / TALIH-PD1.
 *
 * DRAFT ONLY - not compiled/built on device yet.
 *
 * Uses the upstream mt6359-auxadc IIO provider (v6.12.123):
 *   io-channels = <&pmic_auxadc 0>;  // index 0 in mt6358_auxadc_channels = bat_adc
 *   io-channel-names = "batadc";
 *
 * Raw BATADC is a 15-bit code with a 3:1 divider and 1800 mV full scale:
 *   Vbat(mV) = raw * 3 * 1800 / 32768
 * Do NOT use iio_read_channel_processed() for this provider: v6.12
 * mt6359-auxadc returns scale = ratio * 1800 without dividing by 2^bits.
 *
 * Capacity is a coarse OCV lookup from the stock "mediatek,bat_gm30" DT
 * node (battery0_profile_t0: {dod[0.1mAh], voltage[0.1mV], resistance}).
 * This is a bring-up estimator, not a fuel gauge.
 */
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/iio/consumer.h>
#include <linux/kernel.h>
#include <linux/math64.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/workqueue.h>

#define DRV_NAME "mt6358-battery"
#define BAT_POLL_MS 10000
#define BAT_PROFILE_MAX 100
#define BAT_ADC_BITS 15
#define BAT_ADC_FULL_MV 1800
#define BAT_ADC_RATIO 3
#define BAT_DEFAULT_TEMP_DC 250 /* 25.0 C */

struct mt6358_battery {
	struct device *dev;
	struct iio_channel *batadc;
	struct power_supply *psy;
	struct delayed_work work;
	struct mutex lock;
	u32 prof_dod[BAT_PROFILE_MAX];  /* depth of discharge, 0.1 mAh */
	u32 prof_vbat[BAT_PROFILE_MAX]; /* OCV, 0.1 mV */
	int prof_count;
	u32 qmax_dod; /* 0.1 mAh */
	int voltage_mv;
	int capacity;
	int status;
	int temp_dc;
};

static int mt6358_bat_parse_profile(struct mt6358_battery *bat)
{
	struct device_node *np;
	u32 num, val[3];
	int i, ret = 0;

	np = of_find_compatible_node(NULL, NULL, "mediatek,bat_gm30");
	if (!np) {
		dev_warn(bat->dev, "DT node mediatek,bat_gm30 not found\n");
		return -ENODEV;
	}

	if (of_property_read_u32(np, "battery0_profile_t0_num", &num))
		num = BAT_PROFILE_MAX;
	num = min_t(u32, num, BAT_PROFILE_MAX);

	for (i = 0; i < (int)num; i++) {
		ret = of_property_read_u32_index(np, "battery0_profile_t0",
						 i * 3, &val[0]);
		if (ret)
			break;
		ret = of_property_read_u32_index(np, "battery0_profile_t0",
						 i * 3 + 1, &val[1]);
		if (ret)
			break;
		ret = of_property_read_u32_index(np, "battery0_profile_t0",
						 i * 3 + 2, &val[2]);
		if (ret)
			break;
		bat->prof_dod[i] = val[0];
		bat->prof_vbat[i] = val[1];
	}
	of_node_put(np);

	if (i < 2) {
		dev_warn(bat->dev, "battery OCV profile too short (%d)\n", i);
		bat->prof_count = 0;
		return -EINVAL;
	}

	bat->prof_count = i;
	bat->qmax_dod = bat->prof_dod[i - 1];
	if (!bat->qmax_dod) {
		dev_warn(bat->dev, "invalid zero qmax in OCV profile\n");
		bat->prof_count = 0;
		return -EINVAL;
	}

	dev_info(bat->dev, "OCV profile: %d points, qmax=%u.%u mAh, %u.%u..%u.%u mV\n",
		 bat->prof_count, bat->qmax_dod / 10, bat->qmax_dod % 10,
		 bat->prof_vbat[0] / 10, bat->prof_vbat[0] % 10,
		 bat->prof_vbat[bat->prof_count - 1] / 10,
		 bat->prof_vbat[bat->prof_count - 1] % 10);
	return 0;
}

static int mt6358_bat_read_mv(struct mt6358_battery *bat, int *mv)
{
	int raw, ret;
	s64 tmp;

	ret = iio_read_channel_raw(bat->batadc, &raw);
	if (ret)
		return ret;
	if (raw <= 0 || raw > (1 << BAT_ADC_BITS) - 1)
		return -ERANGE;

	tmp = (s64)raw * BAT_ADC_RATIO * BAT_ADC_FULL_MV;
	*mv = (int)div_s64(tmp, 1 << BAT_ADC_BITS);
	return 0;
}

static int mt6358_bat_ocv_capacity(struct mt6358_battery *bat, int mv)
{
	u32 v = (u32)mv * 10; /* 0.1 mV */
	int i;

	if (bat->prof_count < 2 || !bat->qmax_dod)
		return clamp((mv - 3300) * 100 / 1000, 0, 100);

	if (v >= bat->prof_vbat[0])
		return 100;
	if (v <= bat->prof_vbat[bat->prof_count - 1])
		return 0;

	for (i = 0; i < bat->prof_count - 1; i++) {
		u32 v0 = bat->prof_vbat[i];
		u32 v1 = bat->prof_vbat[i + 1];
		u32 d0 = bat->prof_dod[i];
		u32 d1 = bat->prof_dod[i + 1];
		s64 dod;
		int cap;

		if (v <= v0 && v >= v1) {
			if (v0 == v1)
				dod = d0;
			else
				dod = d0 + div_s64((s64)(v0 - v) * (d1 - d0),
						   v0 - v1);
			cap = 100 - (int)div_s64(dod * 100, bat->qmax_dod);
			return clamp(cap, 0, 100);
		}
	}
	return 50;
}

static int mt6358_bat_charger_status(int capacity)
{
	struct power_supply *psy;
	union power_supply_propval val;
	int status = POWER_SUPPLY_STATUS_DISCHARGING;
	int online = 0;

	psy = power_supply_get_by_name("mt6370-charger");
	if (!psy)
		return status;

	if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_ONLINE, &val))
		online = val.intval;

	if (online) {
		status = POWER_SUPPLY_STATUS_CHARGING;
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_STATUS,
					       &val) &&
		    val.intval == POWER_SUPPLY_STATUS_FULL)
			status = POWER_SUPPLY_STATUS_FULL;
		if (status != POWER_SUPPLY_STATUS_FULL && capacity >= 100)
			status = POWER_SUPPLY_STATUS_FULL;
	}

	power_supply_put(psy);
	return status;
}

static void mt6358_bat_refresh(struct mt6358_battery *bat)
{
	int mv, ret, cap;

	ret = mt6358_bat_read_mv(bat, &mv);
	if (!ret && mv >= 2500 && mv <= 5000) {
		bat->voltage_mv = mv;
		cap = mt6358_bat_ocv_capacity(bat, mv);
		bat->capacity = clamp(cap, 0, 100);
	} else {
		dev_dbg_ratelimited(bat->dev,
				    "BATADC read failed (%d), keep %dmV/%d%%\n",
				    ret, bat->voltage_mv, bat->capacity);
		if (!bat->voltage_mv)
			bat->voltage_mv = 3700;
	}

	bat->temp_dc = BAT_DEFAULT_TEMP_DC;
	bat->status = mt6358_bat_charger_status(bat->capacity);
}

static void mt6358_bat_work(struct work_struct *work)
{
	struct mt6358_battery *bat = container_of(work,
						  struct mt6358_battery,
						  work.work);

	mutex_lock(&bat->lock);
	mt6358_bat_refresh(bat);
	mutex_unlock(&bat->lock);

	power_supply_changed(bat->psy);
	schedule_delayed_work(&bat->work, msecs_to_jiffies(BAT_POLL_MS));
}

static int mt6358_bat_get_property(struct power_supply *psy,
				   enum power_supply_property psp,
				   union power_supply_propval *val)
{
	struct mt6358_battery *bat = power_supply_get_drvdata(psy);
	int ret = 0;

	mutex_lock(&bat->lock);
	switch (psp) {
	case POWER_SUPPLY_PROP_STATUS:
		val->intval = bat->status;
		break;
	case POWER_SUPPLY_PROP_PRESENT:
		val->intval = 1;
		break;
	case POWER_SUPPLY_PROP_TECHNOLOGY:
		val->intval = POWER_SUPPLY_TECHNOLOGY_LION;
		break;
	case POWER_SUPPLY_PROP_CAPACITY:
		val->intval = bat->capacity;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		val->intval = bat->voltage_mv * 1000; /* uV */
		break;
	case POWER_SUPPLY_PROP_TEMP:
		val->intval = bat->temp_dc; /* 0.1 C */
		break;
	case POWER_SUPPLY_PROP_HEALTH:
		val->intval = (bat->voltage_mv && bat->voltage_mv < 3000) ?
			      POWER_SUPPLY_HEALTH_DEAD :
			      POWER_SUPPLY_HEALTH_GOOD;
		break;
	case POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN:
		/* qmax is 0.1 mAh -> uAh */
		val->intval = bat->qmax_dod * 100;
		break;
	default:
		ret = -EINVAL;
		break;
	}
	mutex_unlock(&bat->lock);

	return ret;
}

static enum power_supply_property mt6358_bat_props[] = {
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_TECHNOLOGY,
	POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_TEMP,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN,
};

static const struct power_supply_desc mt6358_bat_desc = {
	.name = "battery",
	.type = POWER_SUPPLY_TYPE_BATTERY,
	.properties = mt6358_bat_props,
	.num_properties = ARRAY_SIZE(mt6358_bat_props),
	.get_property = mt6358_bat_get_property,
};

static int mt6358_battery_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mt6358_battery *bat;
	struct power_supply_config cfg = {};
	int ret;

	bat = devm_kzalloc(dev, sizeof(*bat), GFP_KERNEL);
	if (!bat)
		return -ENOMEM;

	bat->dev = dev;
	bat->capacity = 50;
	bat->voltage_mv = 3700;
	bat->temp_dc = BAT_DEFAULT_TEMP_DC;
	bat->status = POWER_SUPPLY_STATUS_DISCHARGING;
	mutex_init(&bat->lock);

	bat->batadc = devm_iio_channel_get(dev, "batadc");
	if (IS_ERR(bat->batadc))
		return dev_err_probe(dev, PTR_ERR(bat->batadc),
				     "failed to get batadc IIO channel\n");

	ret = mt6358_bat_parse_profile(bat);
	if (ret)
		dev_warn(dev, "OCV profile unavailable (%d), using linear fallback\n",
			 ret);

	cfg.drv_data = bat;
	cfg.of_node = dev->of_node;
	bat->psy = devm_power_supply_register(dev, &mt6358_bat_desc, &cfg);
	if (IS_ERR(bat->psy))
		return dev_err_probe(dev, PTR_ERR(bat->psy),
				     "failed to register battery power_supply\n");

	INIT_DELAYED_WORK(&bat->work, mt6358_bat_work);
	platform_set_drvdata(pdev, bat);

	mt6358_bat_refresh(bat);
	schedule_delayed_work(&bat->work, msecs_to_jiffies(BAT_POLL_MS));

	dev_info(dev, "registered battery: %dmV, %d%%, status=%d\n",
		 bat->voltage_mv, bat->capacity, bat->status);
	return 0;
}

static void mt6358_battery_remove(struct platform_device *pdev)
{
	struct mt6358_battery *bat = platform_get_drvdata(pdev);

	cancel_delayed_work_sync(&bat->work);
}

static const struct of_device_id mt6358_battery_of_match[] = {
	{ .compatible = "mediatek,mt6358-battery" },
	{ },
};
MODULE_DEVICE_TABLE(of, mt6358_battery_of_match);

static struct platform_driver mt6358_battery_driver = {
	.driver = {
		.name = DRV_NAME,
		.of_match_table = mt6358_battery_of_match,
	},
	.probe = mt6358_battery_probe,
	.remove = mt6358_battery_remove,
};
module_platform_driver(mt6358_battery_driver);

MODULE_DESCRIPTION("MT6358 OCV battery monitor (draft)");
MODULE_LICENSE("GPL");
