# Controlling the driver

[Русская версия](API.ru.md)

Programs talk to the driver through `DeviceIoControl`. Everything needed is in [`src/rd_vdd-ioctl.h`](../src/rd_vdd-ioctl.h), and [`examples/vddctl.cpp`](../examples/vddctl.cpp) is a complete example. This page describes protocol version 2.0.0, driver 1.0.0.4. Drivers up to 1.0.0.3 used protocol 1, where a program connected and removed monitors itself. The two are not compatible.

## Open the device

Find the device interface `{ca69b5ab-7d64-4446-9b65-e13ca2b38c15}` with SetupAPI and open its path with `CreateFile` for reading and writing.

Only SYSTEM and elevated members of the local Administrators group get access. The driver checks this both when the device is opened and on every command. The caller must allow the driver to identify it: use `SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION` or leave the default.

The driver has one monitor, shared by all programs. Closing the handle changes nothing.

## Commands

Input and output buffers must have exactly the size of the structures.

| Command | Input | Output |
|---|---|---|
| `IOCTL_GET_PROTOCOL_VERSION` | none | `VIRTUAL_DISPLAY_GET_PROTOCOL_VERSION_OUT` |
| `IOCTL_GET_TARGET` | none | `VIRTUAL_DISPLAY_ADD_OUT` |
| `IOCTL_OFFER_MODE` | `MODE_REQUEST` | `VIRTUAL_DISPLAY_ADD_OUT` |
| `IOCTL_REFRESH_DESCRIPTION` | `MODE_REQUEST` | `VIRTUAL_DISPLAY_ADD_OUT` |
| `IOCTL_SET_RENDER_ADAPTER` | `VIRTUAL_DISPLAY_SET_RENDER_ADAPTER_PARAMS` | none |

Read the version first. A different `Major` means an incompatible driver.

### Find the monitor

The driver connects the monitor by itself as soon as its adapter is ready. Until then commands fail with "device not ready", so try again a little later.

`IOCTL_GET_TARGET` returns `AdapterLuid` and `TargetId`. With them `QueryDisplayConfig` finds the monitor and its name `\\.\DISPLAYn`. If the monitor is not among the active paths, Windows does not show it now, for example because "PC screen only" is chosen. When the picture is duplicated between two graphics cards, call `QueryDisplayConfig` with `QDC_VIRTUAL_MODE_AWARE`: without this flag Windows reports the target under the other card.

### Change the size

If the size is already in the monitor's list, change the mode with `SetDisplayConfig` or `ChangeDisplaySettingsEx`, as for a real monitor. The list has common sizes and the last 16 sizes that were requested, each with its rotated variant where it fits, and sizes from 50% to 150% of the latest one.

For a new size:

1. Send `IOCTL_OFFER_MODE`. The driver adds the size to its list without disconnecting the monitor.
2. Wait up to two seconds until the size appears in `EnumDisplaySettings`, then set it.
3. If it has not appeared, send `IOCTL_REFRESH_DESCRIPTION` with the same data. The driver disconnects the monitor and connects it again, and Windows reads the list anew. The screen blinks, and this takes about three seconds. Then set the size.

Fields of `MODE_REQUEST`:

| Field | Allowed values |
|---|---|
| `Width`, `Height` | 320 to 7680 by 200 to 4320 |
| `RefreshRate` | 24 to 240 in Hz, or 24000 to 240000 in mHz (59940 is 59.94 Hz) |

Both commands return the monitor's identifiers again. Take them from the answer: they may change.

### Choose the graphics card

On a PC with several GPUs, `IOCTL_SET_RENDER_ADAPTER` with the LUID of the card tells Windows where to render the virtual monitor.

## Limitations

- x64 only.
- HDR and wide colour are declared to Windows but have not been tested.
- There is always exactly one monitor. To be without it, choose "PC screen only" in Windows, or disable or remove the driver.
