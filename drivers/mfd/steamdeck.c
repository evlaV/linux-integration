// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Steam Deck EC MFD core driver
 *
 * Copyright (C) 2021-2026 Valve Corporation
 */

#include <linux/acpi.h>
#include <linux/dmi.h>
#include <linux/io.h>
#include <linux/mfd/core.h>
#include <linux/platform_device.h>
#include <linux/sizes.h>
#include <linux/sysfs.h>

/**
 * struct steamdeck - Steam Deck MFD core state
 * @mura:	mapping of the display's mura correction data, or NULL
 * @mura_size:	size of @mura in bytes
 */
struct steamdeck {
	void __iomem *mura;
	size_t mura_size;
};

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
	{ .name = "steamdeck-usb-role" },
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

/*
 * Galileo (Steam Deck OLED) keeps the display's factory mura correction data
 * in the BIOS flash, which firmware describes as a memory resource (_CRS) of
 * VLV0100. Expose it read-only to root, so userspace doesn't need /dev/mem.
 */
static ssize_t mura_read(struct file *filp, struct kobject *kobj,
			 const struct bin_attribute *attr, char *buf,
			 loff_t off, size_t count)
{
	struct steamdeck *sd = dev_get_drvdata(kobj_to_dev(kobj));

	/* sysfs has already clamped off + count to the attribute size. */
	memcpy_fromio(buf, sd->mura + off, count);

	return count;
}

static const BIN_ATTR_ADMIN_RO(mura, 0);

static const struct bin_attribute *const steamdeck_bin_attrs[] = {
	&bin_attr_mura,
	NULL
};

static umode_t steamdeck_bin_attr_visible(struct kobject *kobj,
					  const struct bin_attribute *attr,
					  int n)
{
	struct steamdeck *sd = dev_get_drvdata(kobj_to_dev(kobj));

	return sd->mura ? attr->attr.mode : 0;
}

static size_t steamdeck_bin_attr_size(struct kobject *kobj,
				      const struct bin_attribute *attr, int n)
{
	struct steamdeck *sd = dev_get_drvdata(kobj_to_dev(kobj));

	return sd->mura_size;
}

static const struct attribute_group steamdeck_group = {
	.bin_attrs = steamdeck_bin_attrs,
	.is_bin_visible = steamdeck_bin_attr_visible,
	.bin_size = steamdeck_bin_attr_size,
};
__ATTRIBUTE_GROUPS(steamdeck);

/*
 * The mura data is optional: without it, or if it can't be mapped, only the
 * mura attribute is missing, so never fail the probe over it.
 */
static void steamdeck_map_mura(struct platform_device *pdev,
			       struct steamdeck *sd)
{
	struct device *dev = &pdev->dev;
	struct resource *res;
	void __iomem *mura;

	/* Firmware without the mura resource: nothing to expose. */
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res)
		return;

	/* The window lives in the BIOS flash, so it can't be large. */
	if (!resource_size(res) || resource_size(res) > SZ_16M) {
		dev_warn(dev, "ignoring mura data with invalid size: %pR\n", res);
		return;
	}

	mura = devm_ioremap_resource(dev, res);
	if (IS_ERR(mura)) {
		dev_warn(dev, "failed to map mura data %pR: %pe\n", res, mura);
		return;
	}

	sd->mura = mura;
	sd->mura_size = resource_size(res);
}

static int steamdeck_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct acpi_device *adev = ACPI_COMPANION(dev);
	struct steamdeck *sd;
	int ret;

	sd = devm_kzalloc(dev, sizeof(*sd), GFP_KERNEL);
	if (!sd)
		return -ENOMEM;
	platform_set_drvdata(pdev, sd);

	steamdeck_map_mura(pdev, sd);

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
		.dev_groups = steamdeck_groups,
	},
};
module_platform_driver(steamdeck_driver);

MODULE_AUTHOR("Andrey Smirnov <andrew.smirnov@gmail.com>");
MODULE_DESCRIPTION("Steam Deck EC MFD core driver");
MODULE_LICENSE("GPL");
