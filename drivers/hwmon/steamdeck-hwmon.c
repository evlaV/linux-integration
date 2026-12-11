// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Steam Deck EC sensors driver
 *
 * Copyright (C) 2021-2026 Valve Corporation
 */

#include <linux/acpi.h>
#include <linux/dmi.h>
#include <linux/hwmon.h>
#include <linux/platform_device.h>

#define STEAMDECK_HWMON_NAME	"steamdeck-hwmon"

#define STEAMDECK_ACPI_PD_CURRENT	"PDAM"
#define STEAMDECK_ACPI_PD_VOLTAGE	"PDVL"
#define STEAMDECK_ACPI_BATTERY_TEMP	"BATT"
#define STEAMDECK_ACPI_FAN_SPEED	"FANR"
#define STEAMDECK_ACPI_FAN_TARGET_GET	"FSSR"
#define STEAMDECK_ACPI_FAN_TARGET_SET	"FANS"
#define STEAMDECK_ACPI_FAN_CHECK	"FANC"

struct steamdeck_hwmon {
	struct acpi_device *adev;
	bool has_battery_temp;
	bool has_pd_contract;
};

/*
 * The Steam Machine is not powered over USB Type-C PD, so it never has a PD
 * contract to report: PDVL and PDAM exist in its firmware but always read 0.
 */
static const struct dmi_system_id steamdeck_hwmon_no_pd_dmi_table[] = {
	{
		/* Valve Steam Machine */
		.matches = {
			DMI_EXACT_MATCH(DMI_SYS_VENDOR, "Valve"),
			DMI_EXACT_MATCH(DMI_PRODUCT_NAME, "Fremont"),
		},
	},
	{ }
};

static long
steamdeck_hwmon_get(struct steamdeck_hwmon *sd, acpi_string method)
{
	unsigned long long val;

	if (ACPI_FAILURE(acpi_evaluate_integer(sd->adev->handle,
					       method, NULL, &val)))
		return -EIO;

	return val;
}

static int
steamdeck_hwmon_read(struct device *dev, enum hwmon_sensor_types type,
		     u32 attr, int channel, long *out)
{
	struct steamdeck_hwmon *sd = dev_get_drvdata(dev);

	switch (type) {
	case hwmon_curr:
		if (attr != hwmon_curr_input)
			return -EOPNOTSUPP;

		*out = steamdeck_hwmon_get(sd, STEAMDECK_ACPI_PD_CURRENT);
		if (*out < 0)
			return *out;
		break;
	case hwmon_in:
		if (attr != hwmon_in_input)
			return -EOPNOTSUPP;

		*out = steamdeck_hwmon_get(sd, STEAMDECK_ACPI_PD_VOLTAGE);
		if (*out < 0)
			return *out;
		break;
	case hwmon_temp:
		if (attr != hwmon_temp_input)
			return -EOPNOTSUPP;

		*out = steamdeck_hwmon_get(sd, STEAMDECK_ACPI_BATTERY_TEMP);
		if (*out < 0)
			return *out;
		/*
		 * Assuming BATT returns deg C we need to multiply it
		 * by 1000 to convert to mC
		 */
		*out *= 1000;
		break;
	case hwmon_fan:
		switch (attr) {
		case hwmon_fan_input:
			*out = steamdeck_hwmon_get(sd, STEAMDECK_ACPI_FAN_SPEED);
			if (*out < 0)
				return *out;
			break;
		case hwmon_fan_target:
			*out = steamdeck_hwmon_get(sd, STEAMDECK_ACPI_FAN_TARGET_GET);
			if (*out < 0)
				return *out;
			break;
		case hwmon_fan_fault:
			*out = steamdeck_hwmon_get(sd, STEAMDECK_ACPI_FAN_CHECK);
			if (*out < 0)
				return *out;
			/*
			 * FANC (Fan check):
			 * 0: Abnormal
			 * 1: Normal
			 */
			*out = !*out;
			break;
		default:
			return -EOPNOTSUPP;
		}
		break;
	default:
		return -EOPNOTSUPP;
	}

	return 0;
}

static int
steamdeck_hwmon_read_string(struct device *dev, enum hwmon_sensor_types type,
			    u32 attr, int channel, const char **str)
{
	switch (type) {
		/*
		 * These two aren't, strictly speaking, measured. EC
		 * firmware just reports what PD negotiation resulted
		 * in.
		 */
	case hwmon_curr:
		*str = "PD Contract Current";
		break;
	case hwmon_in:
		*str = "PD Contract Voltage";
		break;
	case hwmon_temp:
		*str = "Battery Temp";
		break;
	case hwmon_fan:
		*str = "System Fan";
		break;
	default:
		return -EOPNOTSUPP;
	}

	return 0;
}

static int
steamdeck_hwmon_write(struct device *dev, enum hwmon_sensor_types type,
		      u32 attr, int channel, long val)
{
	struct steamdeck_hwmon *sd = dev_get_drvdata(dev);

	if (type != hwmon_fan ||
	    attr != hwmon_fan_target)
		return -EOPNOTSUPP;

	/* 7300 RPM is the maximum fan speed supported by the EC firmware. */
	val = clamp_val(val, 0, 7300);

	if (ACPI_FAILURE(acpi_execute_simple_method(sd->adev->handle,
						    STEAMDECK_ACPI_FAN_TARGET_SET,
						    val)))
		return -EIO;

	return 0;
}

static umode_t
steamdeck_hwmon_is_visible(const void *data, enum hwmon_sensor_types type,
			   u32 attr, int channel)
{
	const struct steamdeck_hwmon *sd = data;

	/* Models without a battery, like the Steam Machine, have no BATT */
	if (type == hwmon_temp && !sd->has_battery_temp)
		return 0;

	if ((type == hwmon_in || type == hwmon_curr) && !sd->has_pd_contract)
		return 0;

	if (type == hwmon_fan &&
	    attr == hwmon_fan_target)
		return 0644;

	return 0444;
}

static const struct hwmon_channel_info *steamdeck_hwmon_info[] = {
	HWMON_CHANNEL_INFO(in,
			   HWMON_I_INPUT | HWMON_I_LABEL),
	HWMON_CHANNEL_INFO(curr,
			   HWMON_C_INPUT | HWMON_C_LABEL),
	HWMON_CHANNEL_INFO(temp,
			   HWMON_T_INPUT | HWMON_T_LABEL),
	HWMON_CHANNEL_INFO(fan,
			   HWMON_F_INPUT | HWMON_F_LABEL |
			   HWMON_F_TARGET | HWMON_F_FAULT),
	NULL
};

static const struct hwmon_ops steamdeck_hwmon_ops = {
	.is_visible = steamdeck_hwmon_is_visible,
	.read = steamdeck_hwmon_read,
	.read_string = steamdeck_hwmon_read_string,
	.write = steamdeck_hwmon_write,
};

static const struct hwmon_chip_info steamdeck_hwmon_chip_info = {
	.ops = &steamdeck_hwmon_ops,
	.info = steamdeck_hwmon_info,
};

static int steamdeck_hwmon_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct steamdeck_hwmon *sd;
	struct device *hwmon;

	sd = devm_kzalloc(dev, sizeof(*sd), GFP_KERNEL);
	if (!sd)
		return -ENOMEM;

	sd->adev = ACPI_COMPANION(dev->parent);
	sd->has_battery_temp = acpi_has_method(sd->adev->handle,
					       STEAMDECK_ACPI_BATTERY_TEMP);
	sd->has_pd_contract = !dmi_check_system(steamdeck_hwmon_no_pd_dmi_table);

	hwmon = devm_hwmon_device_register_with_info(dev,
						     "steamdeck_hwmon",
						     sd,
						     &steamdeck_hwmon_chip_info,
						     NULL);
	if (IS_ERR(hwmon))
		return dev_err_probe(dev, PTR_ERR(hwmon),
				     "Failed to register HWMON device\n");

	return 0;
}

static const struct platform_device_id steamdeck_hwmon_id_table[] = {
	{ .name = STEAMDECK_HWMON_NAME },
	{}
};
MODULE_DEVICE_TABLE(platform, steamdeck_hwmon_id_table);

static struct platform_driver steamdeck_hwmon_driver = {
	.probe = steamdeck_hwmon_probe,
	.driver = {
		.name = STEAMDECK_HWMON_NAME,
	},
	.id_table = steamdeck_hwmon_id_table,
};
module_platform_driver(steamdeck_hwmon_driver);

MODULE_AUTHOR("Andrey Smirnov <andrew.smirnov@gmail.com>");
MODULE_DESCRIPTION("Steam Deck EC sensors driver");
MODULE_LICENSE("GPL");
