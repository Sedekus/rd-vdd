# rd-vdd: virtual display driver for Windows

[Русская версия](README.ru.md)

rd-vdd adds virtual monitors to Windows 10 and 11 (x64). A program asks the driver for a monitor of any size, and Windows treats it like a real one: it appears in Display settings, windows can be moved to it, and it can be captured. It was made for the ReachRD remote desktop app, but any program running as administrator can use it.

## What it does

- Up to 10 virtual monitors at once, from 320×200 to 7680×4320, 24 to 240 Hz.
- Any size, including phone and foldable screens such as 2256×2504, with portrait and landscape variants.
- Windows remembers the place, scale and duplicate/extend choice of each monitor between connections.
- Hardware cursor support: the pointer is not drawn into the captured picture.
- If the controlling program crashes or hangs, the monitors disappear by themselves after 3 seconds.
- User mode only (UMDF, IddCx). There is no kernel code of our own.

The driver does not capture or send the picture anywhere. It has no network code.

## Before you install

- **There is no driver signed by a trusted publisher here, and no ready-made download.** You build the driver yourself, and the install script signs it with a one-off certificate that only your PC trusts. Read [what the script changes](docs/INSTALL.md#what-the-script-changes) first.
- After installation no monitor appears until a program asks for one. The example `vddctl` does that.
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
.\out\vddctl.exe 1920 1080 60      # a monitor appears, Enter removes it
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
| `examples/vddctl.cpp` | A small program that connects one monitor |
| `scripts/` | Package download, build, install, uninstall |

## License

[Microsoft Public License (MS-PL)](LICENSE). The driver is based on [SudoVDA](https://github.com/SudoMaker/SudoVDA) and on the Microsoft Indirect Display Driver sample, see [NOTICE](NOTICE.txt). It is provided as is, without any warranty.
