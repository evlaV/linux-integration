// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Steam Deck EC controller board power control
 *
 * Copyright (C) 2026 Valve Corporation
 */

#include <linux/acpi.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>

#define DRV_NAME "steamdeck-board-power"

/*
 * SCBP switches power to the built-in controller hardware: the controller
 * board on the Steam Deck, the Steam Controller dongle on the Steam Machine.
 */
#define PSY_NAME "aux-board-power"

#define STEAMDECK_ACPI_BOARD_POWER	"SCBP"

struct steamdeck_board_power {
	struct acpi_device *adev;
	/* Protects load_switch_state and serializes SCBP calls. */
	struct mutex lock;
	int load_switch_state;
};

static int steamdeck_board_power_get_property(struct power_supply *psy,
					      enum power_supply_property psp,
					      union power_supply_propval *val)
{
	struct steamdeck_board_power *priv = power_supply_get_drvdata(psy);

	switch (psp) {
	case POWER_SUPPLY_PROP_LOAD_SWITCH:
		break;
	case POWER_SUPPLY_PROP_SCOPE:
		val->intval = POWER_SUPPLY_SCOPE_DEVICE;
		return 0;
	default:
		return -EINVAL;
	}

	guard(mutex)(&priv->lock);
	val->intval = priv->load_switch_state;

	return 0;
}

static int steamdeck_board_power_set_property(struct power_supply *psy,
					      enum power_supply_property psp,
					      const union power_supply_propval *val)
{
	struct steamdeck_board_power *priv = power_supply_get_drvdata(psy);
	bool enabled;
	int ret = 0;

	if (psp != POWER_SUPPLY_PROP_LOAD_SWITCH)
		return -EINVAL;

	switch (val->intval) {
	case POWER_SUPPLY_LOAD_SWITCH_ON:
		enabled = true;
		break;
	case POWER_SUPPLY_LOAD_SWITCH_OFF:
		enabled = false;
		break;
	default:
		return -EINVAL;
	}

	scoped_guard(mutex, &priv->lock) {
		if (ACPI_FAILURE(acpi_execute_simple_method(priv->adev->handle,
							    STEAMDECK_ACPI_BOARD_POWER,
							    enabled)))
			ret = -EIO;
		else
			priv->load_switch_state = val->intval;
	}

	if (!ret)
		power_supply_changed(psy);

	return ret;
}

static int steamdeck_board_power_property_is_writeable(struct power_supply *psy,
						       enum power_supply_property psp)
{
	return psp == POWER_SUPPLY_PROP_LOAD_SWITCH;
}

static const enum power_supply_property steamdeck_board_power_properties[] = {
	POWER_SUPPLY_PROP_LOAD_SWITCH,
	POWER_SUPPLY_PROP_SCOPE,
};

static const struct power_supply_desc steamdeck_board_power_desc = {
	.name = PSY_NAME,
	.type = POWER_SUPPLY_TYPE_UNKNOWN,
	.load_switches = BIT(POWER_SUPPLY_LOAD_SWITCH_UNKNOWN) |
			 BIT(POWER_SUPPLY_LOAD_SWITCH_ON) |
			 BIT(POWER_SUPPLY_LOAD_SWITCH_OFF),
	.properties = steamdeck_board_power_properties,
	.num_properties = ARRAY_SIZE(steamdeck_board_power_properties),
	.get_property = steamdeck_board_power_get_property,
	.set_property = steamdeck_board_power_set_property,
	.property_is_writeable = steamdeck_board_power_property_is_writeable,
};

static int steamdeck_board_power_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct power_supply_config cfg = {};
	struct steamdeck_board_power *priv;
	int ret;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->adev = ACPI_COMPANION(dev->parent);
	ret = devm_mutex_init(dev, &priv->lock);
	if (ret)
		return ret;

	/*
	 * SCBP is write-only. Report the state as unknown until userspace has
	 * successfully selected one, then cache the last requested state.
	 */
	priv->load_switch_state = POWER_SUPPLY_LOAD_SWITCH_UNKNOWN;
	cfg.drv_data = priv;

	return PTR_ERR_OR_ZERO(devm_power_supply_register(dev,
							  &steamdeck_board_power_desc,
							  &cfg));
}

static const struct platform_device_id steamdeck_board_power_id[] = {
	{ DRV_NAME, 0 },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(platform, steamdeck_board_power_id);

static struct platform_driver steamdeck_board_power_driver = {
	.driver = {
		.name = DRV_NAME,
	},
	.probe = steamdeck_board_power_probe,
	.id_table = steamdeck_board_power_id,
};
module_platform_driver(steamdeck_board_power_driver);

MODULE_DESCRIPTION("Steam Deck EC controller board power control");
MODULE_AUTHOR("Heitor Alves de Siqueira <halves@igalia.com>");
MODULE_LICENSE("GPL");
