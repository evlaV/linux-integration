// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Steam Deck EC MFD core driver
 *
 * Copyright (C) 2021-2026 Valve Corporation
 */

#include <linux/acpi.h>
#include <linux/dmi.h>
#include <linux/mfd/core.h>
#include <linux/platform_device.h>

#define STEAMDECK_STA_OK			\
	(ACPI_STA_DEVICE_ENABLED |		\
	 ACPI_STA_DEVICE_PRESENT |		\
	 ACPI_STA_DEVICE_FUNCTIONING)

static const struct mfd_cell steamdeck_cells[] = {
	{ .name = "steamdeck-hwmon"  },
};

/*
 * SCBP switches power to the built-in controller hardware: the controller
 * board on the Steam Deck, the Steam Controller dongle on the Steam Machine.
 * Not every firmware implements it, so only register the cell when it does.
 */
static const struct mfd_cell steamdeck_board_power_cell = {
	.name = "steamdeck-board-power",
};

/*
 * Cells that only apply to the Steam Deck handhelds:
 *
 * - The status LED next to the power button. The Steam Machine's lights are
 *   an RGB LED array with a driver of their own, not the EC status LED.
 *
 * - USB Type-C status changes, reported by the EC through query event 0x9C,
 *   which notifies VLV0100 (0x80). They are only needed to switch the port's
 *   USB data role, and the Steam Machine can't function as a USB gadget.
 *
 * - Battery charge control (end threshold and charge-rate limit). The Steam
 *   Machine has no battery.
 */
static const struct mfd_cell steamdeck_handheld_cells[] = {
	{ .name = "steamdeck-leds"   },
	{ .name = "steamdeck-extcon" },
	{ .name = "steamdeck-charge-control" },
};

static const struct dmi_system_id steamdeck_not_handheld_dmi_table[] = {
	{
		/* Valve Steam Machine */
		.matches = {
			DMI_EXACT_MATCH(DMI_SYS_VENDOR, "Valve"),
			DMI_EXACT_MATCH(DMI_PRODUCT_NAME, "Fremont"),
		},
	},
	{ }
};

static int steamdeck_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct acpi_device *adev = ACPI_COMPANION(dev);
	unsigned long long sta;
	acpi_status status;
	int ret;

	status = acpi_evaluate_integer(adev->handle, "_STA", NULL, &sta);
	if (ACPI_FAILURE(status)) {
		dev_err(dev, "Status check failed (0x%x)\n", status);
		return -EIO;
	}

	if ((sta & STEAMDECK_STA_OK) != STEAMDECK_STA_OK) {
		dev_err(dev, "Device is not ready\n");
		return -EIO;
	}

	ret = devm_mfd_add_devices(dev, PLATFORM_DEVID_NONE,
				   steamdeck_cells, ARRAY_SIZE(steamdeck_cells),
				   NULL, 0, NULL);
	if (ret)
		return ret;

	if (acpi_has_method(adev->handle, "SCBP")) {
		ret = devm_mfd_add_devices(dev, PLATFORM_DEVID_NONE,
					   &steamdeck_board_power_cell, 1,
					   NULL, 0, NULL);
		if (ret)
			return ret;
	}

	if (dmi_check_system(steamdeck_not_handheld_dmi_table))
		return 0;

	return devm_mfd_add_devices(dev, PLATFORM_DEVID_NONE,
				    steamdeck_handheld_cells,
				    ARRAY_SIZE(steamdeck_handheld_cells),
				    NULL, 0, NULL);
}

static const struct acpi_device_id steamdeck_device_ids[] = {
	{ "VLV0100", 0 },
	{ },
};
MODULE_DEVICE_TABLE(acpi, steamdeck_device_ids);

static struct platform_driver steamdeck_driver = {
	.probe = steamdeck_probe,
	.driver = {
		.name = "steamdeck",
		.acpi_match_table = steamdeck_device_ids,
	},
};
module_platform_driver(steamdeck_driver);

MODULE_AUTHOR("Andrey Smirnov <andrew.smirnov@gmail.com>");
MODULE_DESCRIPTION("Steam Deck EC MFD core driver");
MODULE_LICENSE("GPL");
