.. SPDX-License-Identifier: GPL-2.0-or-later

Kernel driver steamdeck-hwmon
=============================

Supported hardware:

  * Valve Steam Deck
  * Valve Steam Machine

    Prefix: 'steamdeck_hwmon'

    Addresses scanned: -

    Datasheet: Not publicly available. The sensors are exposed by the
    Embedded Controller (EC) firmware through ACPI methods of the
    VLV0100 device.

Author: Andrey Smirnov <andrew.smirnov@gmail.com>

Description
-----------

This driver exposes the hardware monitoring features provided by the EC
firmware on Valve Steam Deck and Steam Machine devices. It is a child
driver of the steamdeck MFD core driver and reads all values through ACPI
methods.

The current and voltage channels are negotiated as part of the USB Power
Delivery (PD) contract with the attached power source, so their values change
with PD renegotiation and do not necessarily reflect the instantaneous
electrical measurements. The Steam Machine is not powered over USB PD and does
not expose these channels, nor the battery temperature channel.

The fan speed can be controlled by writing a target speed to
fan1_target. Setting a target that is too low may cause the device to
overheat; use with care.

Sysfs entries
-------------

======================= =======================================================
curr1_input             PD contract current in mA (read-only). ACPI
                        method PDAM. Not present on the Steam Machine,
                        which is not powered over USB PD.
curr1_label             "PD Contract Current"
in0_input               PD contract voltage in mV (read-only). ACPI
                        method PDVL. Not present on the Steam Machine,
                        which is not powered over USB PD.
in0_label               "PD Contract Voltage"
temp1_input             Battery temperature in millidegrees Celsius
                        (read-only). ACPI method BATT. Only present
                        when the firmware provides BATT, so not on
                        models without a battery.
temp1_label             "Battery Temp"
fan1_input              Fan speed in RPM (read-only). ACPI method FANR.
fan1_label              "System Fan"
fan1_target             Fan target speed in RPM (read/write). Reads use
                        ACPI method FSSR, writes use FANS. Written
                        values are clamped to the range [0, 7300],
                        where 7300 RPM is the maximum fan speed
                        supported by the EC firmware. Writing 0 does
                        not request 0 RPM, it hands fan control back to
                        the EC firmware. Reads return 0 until a new
                        target is written.
fan1_fault              Fan fault indicator (read-only). ACPI method
                        FANC reports 0 on abnormal fan operation, which
                        this attribute reports as 1.
======================= =======================================================
