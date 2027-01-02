// SPDX-License-Identifier: GPL-2.0-only
/*
 * Himax HX83102P 1600x2176 DSI panel driver (MT6771 TALIH-PD1 / tb8788p1).
 * Init table from vendor 4.14 hx83102p_2082110afh036002_53c driver.
 * IT6112 bridge replay / resume sequencing is not implemented yet.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/leds.h>
#include <linux/module.h>
#include <linux/of.h>

#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>

#include <video/mipi_display.h>

#include "panel-hx83102p-init.h"

struct hx83102p {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct gpio_desc *reset;
	struct gpio_desc *dvdd;
	struct gpio_desc *avdd;
	struct gpio_desc *ext_pwr;
	struct gpio_desc *bl;
	struct led_classdev led;
	unsigned int brightness;
	bool prepared;
};

static inline struct hx83102p *panel_to_hx83102p(struct drm_panel *panel)
{
	return container_of(panel, struct hx83102p, panel);
}

static const struct drm_display_mode hx83102p_mode = {
	.clock = 233900,
	.hdisplay = 1600,
	.hsync_start = 1600 + 42,
	.hsync_end = 1600 + 42 + 14,
	.htotal = 1600 + 42 + 14 + 28,
	.vdisplay = 2176,
	.vsync_start = 2176 + 103,
	.vsync_end = 2176 + 103 + 8,
	.vtotal = 2176 + 103 + 8 + 28,
	.type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED,
};

static void hx83102p_gpio(struct gpio_desc *gpio, int val)
{
	if (gpio)
		gpiod_set_value_cansleep(gpio, val);
}

static int hx83102p_send_init(struct hx83102p *ctx)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(hx83102p_init_cmds); i++) {
		const struct hx83102p_init_cmd *c = &hx83102p_init_cmds[i];
		u8 buf[32];

		if (c->is_long) {
			buf[0] = c->cmd;
			memcpy(&buf[1], c->data, c->len);
			ret = mipi_dsi_dcs_write_buffer(dsi, buf, c->len + 1);
		} else {
			ret = mipi_dsi_dcs_write(dsi, c->cmd, c->data, c->len);
		}
		if (ret < 0) {
			dev_err(&dsi->dev, "init cmd 0x%02x failed: %d\n",
				c->cmd, ret);
			return ret;
		}
		if (c->delay_ms)
			msleep(c->delay_ms);
	}

	return 0;
}

static int hx83102p_set_brightness(struct hx83102p *ctx, unsigned int level)
{
	u8 buf[2];
	unsigned int val;

	if (level > 255)
		level = 255;
	val = level ? level * 4095 / 255 : 0;
	buf[0] = (val >> 8) & 0x0f;
	buf[1] = val & 0xff;

	return mipi_dsi_dcs_write(ctx->dsi, MIPI_DCS_SET_DISPLAY_BRIGHTNESS,
				  buf, sizeof(buf));
}

static int hx83102p_led_set(struct led_classdev *led,
			    enum led_brightness value)
{
	struct hx83102p *ctx = container_of(led, struct hx83102p, led);

	ctx->brightness = value;
	if (!ctx->prepared)
		return 0;
	return hx83102p_set_brightness(ctx, value);
}

static int hx83102p_panel_prepare(struct drm_panel *panel)
{
	struct hx83102p *ctx = panel_to_hx83102p(panel);
	struct mipi_dsi_device *dsi = ctx->dsi;
	int ret;

	if (ctx->prepared)
		return 0;

	hx83102p_gpio(ctx->ext_pwr, 1);
	hx83102p_gpio(ctx->dvdd, 1);
	msleep(2);
	hx83102p_gpio(ctx->avdd, 1);
	msleep(5);

	hx83102p_gpio(ctx->reset, 1);
	msleep(5);
	hx83102p_gpio(ctx->reset, 0);
	msleep(15);
	hx83102p_gpio(ctx->reset, 1);
	msleep(120);

	ret = hx83102p_send_init(ctx);
	if (ret) {
		dev_err(&dsi->dev, "panel init failed: %d\n", ret);
		return ret;
	}

	ctx->prepared = true;
	ret = hx83102p_set_brightness(ctx, ctx->brightness ?: 204);
	if (ret)
		dev_warn(&dsi->dev, "initial brightness failed: %d\n", ret);
	hx83102p_gpio(ctx->bl, 1);

	return 0;
}

static int hx83102p_panel_unprepare(struct drm_panel *panel)
{
	struct hx83102p *ctx = panel_to_hx83102p(panel);

	if (!ctx->prepared)
		return 0;

	hx83102p_gpio(ctx->bl, 0);
	mipi_dsi_dcs_write(ctx->dsi, MIPI_DCS_SET_DISPLAY_OFF, NULL, 0);
	msleep(20);
	mipi_dsi_dcs_write(ctx->dsi, MIPI_DCS_ENTER_SLEEP_MODE, NULL, 0);
	msleep(120);
	ctx->prepared = false;
	hx83102p_gpio(ctx->reset, 0);

	return 0;
}

static int hx83102p_panel_get_modes(struct drm_panel *panel,
				    struct drm_connector *connector)
{
	struct drm_display_mode *mode;

	mode = drm_mode_duplicate(connector->dev, &hx83102p_mode);
	if (!mode)
		return -ENOMEM;

	drm_mode_set_name(mode);
	mode->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	connector->display_info.width_mm = 143;
	connector->display_info.height_mm = 239;
	drm_mode_probed_add(connector, mode);

	return 1;
}

static const struct drm_panel_funcs hx83102p_drm_funcs = {
	.prepare = hx83102p_panel_prepare,
	.unprepare = hx83102p_panel_unprepare,
	.get_modes = hx83102p_panel_get_modes,
};

static int hx83102p_panel_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct hx83102p *ctx;
	int ret;

	ctx = devm_kzalloc(dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->dsi = dsi;
	ctx->brightness = 204;
	ctx->reset = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(ctx->reset))
		return dev_err_probe(dev, PTR_ERR(ctx->reset),
				     "failed to get reset gpio\n");
	ctx->dvdd = devm_gpiod_get_optional(dev, "dvdd", GPIOD_OUT_LOW);
	if (IS_ERR(ctx->dvdd))
		return dev_err_probe(dev, PTR_ERR(ctx->dvdd),
				     "failed to get dvdd gpio\n");
	ctx->avdd = devm_gpiod_get_optional(dev, "avdd", GPIOD_OUT_LOW);
	if (IS_ERR(ctx->avdd))
		return dev_err_probe(dev, PTR_ERR(ctx->avdd),
				     "failed to get avdd gpio\n");
	ctx->ext_pwr = devm_gpiod_get_optional(dev, "ext-pwr", GPIOD_OUT_LOW);
	if (IS_ERR(ctx->ext_pwr))
		return dev_err_probe(dev, PTR_ERR(ctx->ext_pwr),
				     "failed to get ext-pwr gpio\n");
	ctx->bl = devm_gpiod_get_optional(dev, "bl", GPIOD_OUT_LOW);
	if (IS_ERR(ctx->bl))
		return dev_err_probe(dev, PTR_ERR(ctx->bl),
				     "failed to get bl gpio\n");

	ctx->led.name = "lcd-backlight";
	ctx->led.max_brightness = 255;
	ctx->led.brightness = 204;
	ctx->led.brightness_set_blocking = hx83102p_led_set;
	ret = devm_led_classdev_register(dev, &ctx->led);
	if (ret)
		return dev_err_probe(dev, ret, "failed to register lcd-backlight\n");

	mipi_dsi_set_drvdata(dsi, ctx);
	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_MODE_VIDEO |
			 MIPI_DSI_MODE_VIDEO_SYNC_PULSE;

	drm_panel_init(&ctx->panel, dev, &hx83102p_drm_funcs,
		       DRM_MODE_CONNECTOR_DSI);
	drm_panel_add(&ctx->panel);

	ret = mipi_dsi_attach(dsi);
	if (ret < 0) {
		drm_panel_remove(&ctx->panel);
		return dev_err_probe(dev, ret, "failed to attach to DSI host\n");
	}

	return 0;
}

static void hx83102p_panel_remove(struct mipi_dsi_device *dsi)
{
	struct hx83102p *ctx = mipi_dsi_get_drvdata(dsi);

	mipi_dsi_detach(dsi);
	drm_panel_remove(&ctx->panel);
}

static const struct of_device_id hx83102p_of_match[] = {
	{ .compatible = "hx,hx83102p" },
	{ }
};
MODULE_DEVICE_TABLE(of, hx83102p_of_match);

static struct mipi_dsi_driver hx83102p_panel_driver = {
	.driver = {
		.name = "panel-hx83102p",
		.of_match_table = hx83102p_of_match,
	},
	.probe = hx83102p_panel_probe,
	.remove = hx83102p_panel_remove,
};
module_mipi_dsi_driver(hx83102p_panel_driver);

MODULE_DESCRIPTION("Himax HX83102P DSI panel (MT6771 TALIH-PD1)");
MODULE_LICENSE("GPL");
