// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Steam Deck EC USB role driver
 *
 * The EC negotiates USB Type-C on its own and notifies VLV0100 (0x80) on
 * every port status change. Pass the resulting USB data role on to the USB
 * controller's role switch.
 *
 * Copyright (C) 2021-2026 Valve Corporation
 */
#include <linux/acpi.h>
#include <linux/device.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/usb/role.h>
#include <linux/workqueue.h>

#define ACPI_STEAMDECK_NOTIFY_STATUS	0x80

#define STEAMDECK_ACPI_PD_STATUS	"PDCS"
/* 0 - port connected, 1 - port disconnected */
#define ACPI_STEAMDECK_PORT_CONNECT	BIT(0)
/* 0 - Upstream Facing Port, 1 - Downstream Facing Port */
#define ACPI_STEAMDECK_CUR_DATA_ROLE	BIT(3)
/*
 * Debouncing delay to allow negotiation process to settle. 2s value
 * was arrived at via trial and error.
 */
#define STEAMDECK_ROLE_SWITCH_DELAY	(msecs_to_jiffies(2000))

/*
 * The USB controller whose role we switch. Firmware can point at it with a
 * "usb-role-switch" reference in the _DSD of VLV0100; firmware that doesn't
 * always has it at this path.
 */
#define STEAMDECK_USB_ROLE_SW_PROP	"usb-role-switch"
#define STEAMDECK_USB_ACPI_PATH		"\\_SB.PCI0.GP17.XHC0"

struct steamdeck_usb_role {
	struct acpi_device *adev;
	struct delayed_work role_work;
	struct usb_role_switch *role_sw;
	struct device *dev;
};

static int steamdeck_read_pdcs(struct steamdeck_usb_role *sd,
			       unsigned long long *pdcs)
{
	acpi_status status;

	status = acpi_evaluate_integer(sd->adev->handle,
				       STEAMDECK_ACPI_PD_STATUS, NULL, pdcs);
	if (ACPI_FAILURE(status)) {
		dev_err(sd->dev, "PDCS evaluation failed: %s\n",
			acpi_format_exception(status));
		return -EIO;
	}

	return 0;
}

static void steamdeck_usb_role_work(struct work_struct *work)
{
	struct steamdeck_usb_role *sd =
		container_of(work, struct steamdeck_usb_role, role_work.work);
	unsigned long long pdcs;
	enum usb_role role;
	int ret;

	if (steamdeck_read_pdcs(sd, &pdcs))
		return;

	/*
	 * For "connect" events our role is determined by a bit in PDCS, for
	 * "disconnect" we switch to being a gadget unconditionally: we don't
	 * want to start acting as a USB host until the firmware confirms we
	 * are one.
	 */
	if ((pdcs & ACPI_STEAMDECK_PORT_CONNECT) &&
	    (pdcs & ACPI_STEAMDECK_CUR_DATA_ROLE))
		role = USB_ROLE_HOST;
	else
		role = USB_ROLE_DEVICE;

	dev_dbg(sd->dev, "USB role is %s\n", usb_role_string(role));

	ret = usb_role_switch_set_role(sd->role_sw, role);
	if (ret)
		dev_warn(sd->dev, "Failed to set USB role: %d\n", ret);
}

static void steamdeck_notify(acpi_handle handle, u32 event, void *context)
{
	struct steamdeck_usb_role *sd = context;
	unsigned long long pdcs;
	unsigned long delay;

	if (event != ACPI_STEAMDECK_NOTIFY_STATUS) {
		dev_warn(sd->dev, "Unsupported event [0x%x]\n", event);
		return;
	}

	if (steamdeck_read_pdcs(sd, &pdcs))
		return;

	/*
	 * Process "disconnect" events immediately and "connect" events with a
	 * delay to give the HW time to settle. For example attaching a USB hub
	 * can generate an intermediate event with the "host" bit not set,
	 * followed by one that does have it set.
	 */
	delay = (pdcs & ACPI_STEAMDECK_PORT_CONNECT) ?
		STEAMDECK_ROLE_SWITCH_DELAY : 0;

	mod_delayed_work(system_long_wq, &sd->role_work, delay);
}

static void steamdeck_remove_notify_handler(void *data)
{
	struct steamdeck_usb_role *sd = data;

	acpi_remove_notify_handler(sd->adev->handle, ACPI_DEVICE_NOTIFY,
				   steamdeck_notify);
	cancel_delayed_work_sync(&sd->role_work);
}

static void steamdeck_put_role_sw(void *data)
{
	usb_role_switch_put(data);
}

/* Returns a referenced fwnode of the USB controller */
static struct fwnode_handle *steamdeck_usb_fwnode(struct steamdeck_usb_role *sd)
{
	struct fwnode_handle *fwnode;
	struct acpi_device *adev;
	acpi_handle handle;

	fwnode = fwnode_find_reference(acpi_fwnode_handle(sd->adev),
				       STEAMDECK_USB_ROLE_SW_PROP, 0);
	if (!IS_ERR(fwnode)) {
		dev_dbg(sd->dev, "USB controller from _DSD\n");
		return fwnode;
	}

	if (ACPI_FAILURE(acpi_get_handle(NULL, STEAMDECK_USB_ACPI_PATH,
					 &handle)))
		return ERR_PTR(-ENODEV);

	adev = acpi_fetch_acpi_dev(handle);
	if (!adev)
		return ERR_PTR(-ENODEV);

	dev_dbg(sd->dev, "USB controller from %s\n", STEAMDECK_USB_ACPI_PATH);
	return fwnode_handle_get(acpi_fwnode_handle(adev));
}

static int steamdeck_get_role_sw(struct steamdeck_usb_role *sd)
{
	struct fwnode_handle *fwnode;
	struct device *usb;
	int ret;

	fwnode = steamdeck_usb_fwnode(sd);
	if (IS_ERR(fwnode))
		return PTR_ERR(fwnode);

	/*
	 * The role switch is registered by the dwc3 core device, which dwc3-pci
	 * creates with the controller's ACPI node as its primary fwnode. The
	 * PCI function shares that node but sits on the PCI bus, so looking on
	 * the platform bus only finds the dwc3 device.
	 */
	usb = bus_find_device_by_fwnode(&platform_bus_type, fwnode);
	fwnode_handle_put(fwnode);
	if (!usb)
		return -EPROBE_DEFER;

	sd->role_sw = usb_role_switch_find_by_fwnode(dev_fwnode(usb));
	if (!sd->role_sw) {
		put_device(usb);
		return -EPROBE_DEFER;
	}

	ret = devm_add_action_or_reset(sd->dev, steamdeck_put_role_sw,
				       sd->role_sw);
	if (ret) {
		put_device(usb);
		return ret;
	}

	/*
	 * The switch goes away with the controller's driver. Have the driver
	 * core unbind us first and probe us again once it's back, so we never
	 * hold on to a switch that is no longer registered.
	 *
	 * The dwc3 device itself is created and deleted by its parent's glue
	 * driver (dwc3-pci), and deleting it drops our link to it. Link to the
	 * parent as well: it stays around while its driver is unbound, so we
	 * get probed again when the glue driver comes back.
	 */
	ret = 0;
	if (!device_link_add(sd->dev, usb, DL_FLAG_AUTOPROBE_CONSUMER))
		ret = -EINVAL;
	else if (usb->parent &&
		 !device_link_add(sd->dev, usb->parent,
				  DL_FLAG_AUTOPROBE_CONSUMER))
		ret = -EINVAL;

	put_device(usb);
	return ret;
}

static int steamdeck_usb_role_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct steamdeck_usb_role *sd;
	acpi_status status;
	int ret;

	sd = devm_kzalloc(dev, sizeof(*sd), GFP_KERNEL);
	if (!sd)
		return -ENOMEM;

	sd->adev = ACPI_COMPANION(dev->parent);
	sd->dev = dev;
	INIT_DELAYED_WORK(&sd->role_work, steamdeck_usb_role_work);

	ret = steamdeck_get_role_sw(sd);
	if (ret)
		return dev_err_probe(dev, ret, "USB role switch not available\n");

	/* Set the initial role */
	queue_delayed_work(system_long_wq, &sd->role_work, 0);
	flush_delayed_work(&sd->role_work);

	status = acpi_install_notify_handler(sd->adev->handle,
					     ACPI_DEVICE_NOTIFY,
					     steamdeck_notify, sd);
	if (ACPI_FAILURE(status))
		return dev_err_probe(dev, -EIO,
				     "Error installing ACPI notify handler\n");

	return devm_add_action_or_reset(dev, steamdeck_remove_notify_handler,
					sd);
}

static const struct platform_device_id steamdeck_usb_role_id_table[] = {
	{ .name = "steamdeck-usb-role" },
	{}
};
MODULE_DEVICE_TABLE(platform, steamdeck_usb_role_id_table);

static struct platform_driver steamdeck_usb_role_driver = {
	.probe = steamdeck_usb_role_probe,
	.driver = {
		.name = "steamdeck-usb-role",
	},
	.id_table = steamdeck_usb_role_id_table,
};
module_platform_driver(steamdeck_usb_role_driver);

MODULE_AUTHOR("Andrey Smirnov <andrew.smirnov@gmail.com>");
MODULE_DESCRIPTION("Steam Deck EC USB role driver");
MODULE_LICENSE("GPL");
