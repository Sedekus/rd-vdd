# Controlling the driver

[Русская версия](API.ru.md)

Programs talk to the driver through `DeviceIoControl`. Everything needed is in [`src/rd_vdd-ioctl.h`](../src/rd_vdd-ioctl.h), and [`examples/vddctl.cpp`](../examples/vddctl.cpp) is a complete example. This page describes protocol version 2.1.0, driver 1.1.0.0. Drivers up to 1.0.0.3 used protocol 1, where a program connected and removed monitors itself. The two are not compatible.

## Open the device

Find the device interface `{ca69b5ab-7d64-4446-9b65-e13ca2b38c15}` with SetupAPI and open its path with `CreateFile` for reading and writing.

Only SYSTEM and elevated members of the local Administrators group get access. The driver checks this both when the device is opened and on every command. The caller must allow the driver to identify it: use `SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION` or leave the default.

The original 2.0 monitor commands address the first permanent display and fail if none is configured.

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

## Additions in 2.1

Require Major 2 and Minor ≥ 1. Function numbers are hexadecimal. Prefix each name with `IOCTL_`.

| IOCTL | In | Out |
|---|---|---|
| `LIST_MONITORS` 808 | — | MONITOR_LIST |
| `GET_TARGET_BY_ID` 809 | GUID | VIRTUAL_DISPLAY_ADD_OUT |
| `OFFER_MODE_BY_ID` 80A, `REFRESH_DESCRIPTION_BY_ID` 80B | SELECTED_MODE | VIRTUAL_DISPLAY_ADD_OUT |
| `ADD_VIRTUAL_DISPLAY` 800 | VIRTUAL_DISPLAY_ADD_PARAMS | VIRTUAL_DISPLAY_ADD_OUT |
| `REMOVE_VIRTUAL_DISPLAY` 801 | VIRTUAL_DISPLAY_REMOVE_PARAMS | — |
| `GET_WATCHDOG` 803 | — | VIRTUAL_DISPLAY_GET_WATCHDOG_OUT |
| `DRIVER_PING` 888 | — | — |
| `PING_BY_ID` 80C | GUID | — |
| `APPLY_SETTINGS` 80D | — | — |

Read the first count entries for GUID, current target and temporary flag. The render field reports the requested LUID or zero for automatic selection. SELECTED_MODE pairs a GUID with a MODE_REQUEST.

For ADD pass a valid mode, a unique nonzero GUID of your own and two NUL-terminated strings of up to 13 bytes each. The ten permanent GUIDs are reserved. DeviceName is retained for compatibility. SerialNumber goes into the EDID. The total limit is ten monitors. Send PING_BY_ID with the same GUID every 250 ms while needed. DRIVER_PING renews **all** temporary displays. Timeout and Countdown are seconds, the latter until the earliest expiry or zero. Only temporary displays can expire or be removed.

## Settings

Run elevated. The add command runs until stopped. Use a second window for size and remove, replacing {GUID} with a listed ID including braces. A dash deletes a value. Run apply after changes to reload settings and reconnect monitors. Temporary displays disappear and the desktop may blink.

```powershell
.\out\vddctl version
.\out\vddctl get
.\out\vddctl gpus
.\out\vddctl set PermanentCount 3
.\out\vddctl set Modes '1234x768@60,1600x1000@59940'
.\out\vddctl set Name Studio
.\out\vddctl apply
.\out\vddctl list
.\out\vddctl add 1440 900 60
.\out\vddctl size '{GUID}' 1280 720 60
.\out\vddctl remove '{GUID}'
.\out\vddctl set Name -
```

Only administrators and SYSTEM can write `HKLM\SOFTWARE\ReachRD\VDD`. Missing or invalid values use defaults.

- PermanentCount and Watchdog (DWORD) set 0–10 permanent monitors and 1–60 seconds respectively. Defaults are 1 and 3.
- Modes (SZ) adds up to 64 comma-separated entries within MODE_REQUEST limits, up to 4095 characters. Invalid entries are skipped.
- Name (SZ) replaces ReachRD with 1–13 printable ASCII characters.
- Edid (BINARY) replaces the first permanent descriptor including Name. Pass a 128 or 256 byte file path. get prints hex. The driver checks the header, version 1.0–1.4, extension count and each block checksum before using it. Otherwise it generates the built-in descriptor. A new identity may cause Windows to remember a different layout.
- Gpu (SZ) is the exact description from gpus without the LUID. The first matching hardware render adapter takes priority over application hints. Indirect adapters are excluded. If absent, the application or Windows chooses.
- Hdr (DWORD) defaults to 1. Zero disables HDR and wide colour advertisement. HDR and ARM64 runtime are untested.
