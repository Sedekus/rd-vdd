# Build and install

[Русская версия](INSTALL.ru.md)

## Build

You need Windows x64 and Visual Studio 2022 or newer (Build Tools are enough) with "Desktop development with C++". A separate WDK installation is not needed.

The default is x64. For ARM64 install the MSVC ARM64 tools and append `-Arch arm64` to both commands below. Tests are compiled only. ARM64 installation and runtime are untested.

```powershell
powershell -ExecutionPolicy Bypass -File scripts\get-packages.ps1
powershell -ExecutionPolicy Bypass -File scripts\build.ps1
```

`get-packages.ps1` downloads three Microsoft packages, version 10.0.28000.3231, from nuget.org into `packages\`. Their use is governed by Microsoft's own licence terms.

`build.ps1` compiles the driver, runs the unit tests, checks the INF and creates the catalog. It signs and installs nothing. The output folder `out\` must be empty or absent, so delete it before building again. Result:

| File | Purpose |
|---|---|
| `out\package\rd_vdd.dll`, `.inf`, `.cat` | The driver package, unsigned |
| `out\vddctl.exe` | Example program |
| `out\devgen.exe` | Microsoft tool that creates the device, copied from the WDK |

InfVerif prints warning 2084 about `WUDFRd.sys`. It is expected: that file belongs to Windows and is not part of the package.

## Install

Open PowerShell as administrator in the repository folder:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\install.ps1
```

At the end the script prints the device `ReachRD Virtual Display Adapter` with status `OK`. A new monitor `ReachRD` appears in Settings → System → Display. There, or with Win+P, choose how to use it: duplicate, extend, or show only on one screen. Windows remembers the choice.

Check that the size can be changed:

```powershell
.\out\vddctl.exe 2256 2504 60
```

With no arguments `vddctl` lists monitors. Use `vddctl apply` to load [settings](API.md) without rebooting.

To install on another PC, copy the folders `scripts` and `out` there and run `install.ps1` on it. Visual Studio is not needed on that PC.

### What the script changes

Windows accepts a driver package only if it is signed by a publisher the PC trusts. The script therefore:

1. Creates a self-signed code signing certificate `CN=rd-vdd local build` on this PC and signs the catalog with it.
2. Adds the certificate to the machine stores Trusted Root Certification Authorities and Trusted Publishers.
3. Deletes the private key. It cannot be exported before that, so nobody can sign anything else with this certificate.
4. Creates the device `Root\ReachRD\VDD` and installs the package with `pnputil`.

Test signing mode is not used and Secure Boot does not have to be turned off. A company policy can still forbid such drivers. If you have your own trusted certificate, sign `rd_vdd.cat` with it and do step 4 by hand.

Every run of the script creates a new certificate. `uninstall.ps1` removes all of them.

### Update

Build the new version and run `install.ps1` again. The virtual monitor disappears for a few seconds during the update and then returns to its place.

Version 1.0.0.4 changed the control protocol. Programs written for 1.0.0.3 and earlier have to be [updated](API.md).

## Remove

```powershell
powershell -ExecutionPolicy Bypass -File scripts\uninstall.ps1
```

The script removes the device, package, disconnected RDD0041 monitors, local build certificates and known settings. Monitors with custom EDID product codes may remain in Windows history.

To switch the driver off for a while, disable `ReachRD Virtual Display Adapter` in Device Manager.

## Problems

| What you see | What to do |
|---|---|
| The device is installed, but the new monitor shows nothing | Press Win+P and choose Extend or Duplicate |
| Windows and the pointer went to a monitor you cannot see | Press Win+P and choose "PC screen only" |
| `vddctl` cannot open the driver, error 5 | Run it as administrator |
| `vddctl` cannot open the driver, another error | Check the device status in Device Manager |
| The driver refuses the size | Check the limits in [API](API.md#change-the-size) |
| `build.ps1` says that MSVC is required | Add "Desktop development with C++" in Visual Studio Installer |

The driver writes a few error messages to the debug output with the prefix `rd_vdd:`. DebugView from Sysinternals shows them.
