# Controlling the driver

[Русская версия](API.ru.md)

Programs talk to the driver through `DeviceIoControl`. Everything needed is in [`src/rd_vdd-ioctl.h`](../src/rd_vdd-ioctl.h), and [`examples/vddctl.cpp`](../examples/vddctl.cpp) is a complete example. This page describes protocol version 1.0.0.

## Open the device

Find the device interface `{ca69b5ab-7d64-4446-9b65-e13ca2b38c15}` with SetupAPI and open its path with `CreateFile` for reading and writing.

Only SYSTEM and elevated members of the local Administrators group get access. The driver checks this both when the device is opened and on every command. The caller must allow the driver to identify it: use `SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION` or leave the default.

The driver is meant for one controlling program at a time. The watchdog and the monitor list are shared by all open handles.

## Commands

Input and output buffers must have exactly the size of the structures.

| Command | Input | Output |
|---|---|---|
| `IOCTL_GET_PROTOCOL_VERSION` | none | `VIRTUAL_DISPLAY_GET_PROTOCOL_VERSION_OUT` |
| `IOCTL_ADD_VIRTUAL_DISPLAY` | `VIRTUAL_DISPLAY_ADD_PARAMS` | `VIRTUAL_DISPLAY_ADD_OUT` |
| `IOCTL_REMOVE_VIRTUAL_DISPLAY` | `VIRTUAL_DISPLAY_REMOVE_PARAMS` | none |
| `IOCTL_DRIVER_PING` | none | none |
| `IOCTL_GET_WATCHDOG` | none | `VIRTUAL_DISPLAY_GET_WATCHDOG_OUT` |
| `IOCTL_SET_RENDER_ADAPTER` | `VIRTUAL_DISPLAY_SET_RENDER_ADAPTER_PARAMS` | none |

Read the version first. A different `Major` means an incompatible driver.

### Connect a monitor

Fields of `VIRTUAL_DISPLAY_ADD_PARAMS`:

| Field | Allowed values |
|---|---|
| `Width`, `Height` | 320 to 7680 by 200 to 4320 |
| `RefreshRate` | 24 to 240 in Hz, or 24000 to 240000 in mHz (59940 is 59.94 Hz) |
| `MonitorGuid` | Any non-empty GUID that is not connected right now |
| `DeviceName` | Up to 13 characters and a terminating zero. Checked but not shown: the monitor is always called `ReachRD` |
| `SerialNumber` | Up to 13 characters and a terminating zero |

The answer contains `AdapterLuid` and `TargetId`. With them `QueryDisplayConfig` finds the monitor and its name `\\.\DISPLAYn`. Windows needs a moment to add the monitor to the desktop, so wait for it to appear there.

Use the same GUID and serial number for the same monitor every time. Windows recognises it by them and restores its place, scale and duplicate/extend choice.

The requested size becomes the preferred one. The monitor also offers its rotated variant, sizes from 50% to 150%, common sizes, and the last 16 sizes used with this GUID. Windows itself chooses the mode when the monitor connects and may take another one from the list, for example after the size has changed. Check the current mode and set the one you need.

### Change the size

If the size is already in the monitor's list, change the mode with `SetDisplayConfig` or `ChangeDisplaySettingsEx`, as for a real monitor. For a new size, remove the monitor and add it again with the same GUID.

### Remove a monitor

Pass the same `MonitorGuid`. If there is no such monitor, the command fails with "not found".

### Watchdog

The driver removes all monitors if it hears nothing from the program for 3 seconds. Send `IOCTL_DRIVER_PING` about once a second or more often. Only a ping and a successful connection extend the time. The period can be changed in the [settings](INSTALL.md#settings), and `IOCTL_GET_WATCHDOG` returns it together with the seconds left.

Closing the handle does not remove the monitors by itself.

### Choose the graphics card

On a PC with several GPUs, `IOCTL_SET_RENDER_ADAPTER` with the LUID of the card tells Windows where to render the virtual monitors. Send it before connecting a monitor.

## Limitations

- x64 only.
- HDR and wide colour are declared to Windows but have not been tested.
- The monitors of this driver do not stay after a restart of Windows: a program has to connect them again.
