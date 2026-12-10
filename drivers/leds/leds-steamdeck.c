// SPDX-License-Identifier: GPL-2.0-or-later

/*
 * Steam Deck EC MFD LED cell driver
 *
 * Copyright (C) 2021-2026 Valve Corporation
 *
 */

#include <linux/acpi.h>
#include <linux/dmi.h>
#include <linux/leds.h>
#include <linux/platform_device.h>

#define STEAMDECK_ACPI_LED_BRIGHTNESS		"CHBV"
#define STEAMDECK_ACPI_LED_MULTIPLIER_GET	"GLDM"
#define STEAMDECK_ACPI_LED_MULTIPLIER_SET	"SLDM"

/*
 * The status LED is driven through different EC methods depending on the
 * display panel: the LCD models expose a plain brightness control, while the
 * OLED models expose a dimming multiplier which is used as brightness.
 */
struct steamdeck_led_ops {
	acpi_string set;
	acpi_string get;
};

static const struct steamdeck_led_ops steamdeck_led_lcd_ops = {
	.set = STEAMDECK_ACPI_LED_BRIGHTNESS,
};

static const struct steamdeck_led_ops steamdeck_led_oled_ops = {
	.set = STEAMDECK_ACPI_LED_MULTIPLIER_SET,
	.get = STEAMDECK_ACPI_LED_MULTIPLIER_GET,
};

static const struct dmi_system_id steamdeck_led_dmi_table[] = {
	{
		/* Valve Steam Deck (LCD) */
		.matches = {
			DMI_EXACT_MATCH(DMI_SYS_VENDOR, "Valve"),
			DMI_EXACT_MATCH(DMI_PRODUCT_NAME, "Jupiter"),
		},
		.driver_data = (void *)&steamdeck_led_lcd_ops,
	},
	{
		/* Valve Steam Deck (OLED) */
		.matches = {
			DMI_EXACT_MATCH(DMI_SYS_VENDOR, "Valve"),
			DMI_EXACT_MATCH(DMI_PRODUCT_NAME, "Galileo"),
		},
		.driver_data = (void *)&steamdeck_led_oled_ops,
	},
	{}
};

struct steamdeck_led {
	struct acpi_device *adev;
	struct led_classdev cdev;
	const struct steamdeck_led_ops *ops;
};

static int steamdeck_leds_brightness_set(struct led_classdev *cdev,
					 enum led_brightness value)
{
	struct steamdeck_led *sd = container_of(cdev, struct steamdeck_led,
						cdev);

	if (ACPI_FAILURE(acpi_execute_simple_method(sd->adev->handle,
						    sd->ops->set, value)))
		return -EIO;

	return 0;
}

static enum led_brightness
steamdeck_leds_brightness_get(struct led_classdev *cdev)
{
	struct steamdeck_led *sd = container_of(cdev, struct steamdeck_led,
						cdev);
	unsigned long long value;

	if (ACPI_FAILURE(acpi_evaluate_integer(sd->adev->handle, sd->ops->get,
					       NULL, &value)))
		return -EIO;

	return value;
}

static int steamdeck_leds_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct steamdeck_led *sd;
	const struct dmi_system_id *dmi;
	int ret;

	sd = devm_kzalloc(dev, sizeof(*sd), GFP_KERNEL);
	if (!sd)
		return -ENOMEM;

	sd->adev = ACPI_COMPANION(dev->parent);

	dmi = dmi_first_match(steamdeck_led_dmi_table);
	if (dmi) {
		sd->ops = dmi->driver_data;
	} else {
		dev_warn(dev, "Unrecognized model, assuming LCD LED interface\n");
		sd->ops = &steamdeck_led_lcd_ops;
	}

	sd->cdev.name = "steamdeck:white:status";
	sd->cdev.brightness_set_blocking = steamdeck_leds_brightness_set;
	sd->cdev.max_brightness = 100;
	if (sd->ops->get)
		sd->cdev.brightness_get = steamdeck_leds_brightness_get;

	ret = devm_led_classdev_register(dev, &sd->cdev);
	if (ret) {
		dev_err(dev, "Failed to register LEDs device: %d\n", ret);
		return ret;
	}

	return 0;
}

static const struct platform_device_id steamdeck_leds_id_table[] = {
	{ .name = "steamdeck-leds" },
	{}
};
MODULE_DEVICE_TABLE(platform, steamdeck_leds_id_table);

static struct platform_driver steamdeck_leds_driver = {
	.probe = steamdeck_leds_probe,
	.driver = {
		.name = "steamdeck-leds",
	},
	.id_table = steamdeck_leds_id_table,
};
module_platform_driver(steamdeck_leds_driver);

MODULE_AUTHOR("Andrey Smirnov <andrew.smirnov@gmail.com>");
MODULE_DESCRIPTION("Steam Deck LED driver");
MODULE_LICENSE("GPL");
