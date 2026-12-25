# rd-vdd: virtual display driver for Windows

[Русская версия](README.ru.md)

By default rd-vdd adds one virtual monitor to Windows 10 and 11 (x64). The monitor is there as long as the driver is installed, and Windows treats it like a real one: it appears in Display settings, you choose duplicate, extend or show only on one screen, windows can be moved to it, and it can be captured. It was made for the ReachRD remote desktop app, but it works on its own, and any program running as administrator can change its size.

## What it does

- Version 1.1.0.0 supports 0–10 permanent displays and temporary displays up to ten total. [Settings and commands](docs/API.md) control modes, name, EDID, GPU and HDR advertisement. ARM64 runtime and HDR are untested.
- By default one permanent virtual monitor, from 320×200 to 7680×4320, 24 to 240 Hz. It connects by itself when Windows starts and stays after sleep.
- Any size, including phone and foldable screens such as 2256×2504, with portrait and landscape variants.
- The layout belongs to Windows: it remembers the place, scale and duplicate/extend choice of the monitor.
- Hardware cursor support: the pointer is not drawn into the captured picture.
- No program has to keep running for the monitor to exist.
- User mode only (UMDF, IddCx). There is no kernel code of our own.

The driver does not capture or send the picture anywhere. It has no network code.

## Before you install

- **There is no driver signed by a trusted publisher here, and no ready-made download.** You build the driver yourself, and the install script signs it with a one-off certificate that only your PC trusts. Read [what the script changes](docs/INSTALL.md#what-the-script-changes) first.
- After installation the PC has one more monitor. Windows decides how to show it at first. Press Win+P to change that.
- Tested on Windows 10 22H2 and Windows 11. HDR has not been tested.

## Quick start

You need Visual Studio 2022 or newer (Build Tools are enough) with "Desktop development with C++".

```powershell
git clone https://github.com/Sedekus/rd-vdd.git
cd rd-vdd
powershell -ExecutionPolicy Bypass -File scripts\get-packages.ps1   # WDK and SDK from NuGet, about 320 MB
powershell -ExecutionPolicy Bypass -File scripts\build.ps1          # the package goes to out\package
```

Then in PowerShell opened as administrator, in the same folder:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\install.ps1
.\out\vddctl.exe 2256 2504 60      # switches the virtual monitor to this size
```

To remove everything:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\uninstall.ps1
```

## Documentation

- [Build, install, remove, solve problems](docs/INSTALL.md)
- [Control the driver from your own program](docs/API.md)

## Repository

| Path | Contents |
|---|---|
| `src/` | The driver, its INF, the control header `rd_vdd-ioctl.h` and unit tests |
| `examples/vddctl.cpp` | A small program that finds the monitor and changes its size |
| `scripts/` | Package download, build, install, uninstall |

## License

[Microsoft Public License (MS-PL)](LICENSE). The driver is based on [SudoVDA](https://github.com/SudoMaker/SudoVDA) and on the Microsoft Indirect Display Driver sample, see [NOTICE](NOTICE.txt). It is provided as is, without any warranty.
