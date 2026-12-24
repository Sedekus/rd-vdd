# Build and install

[Русская версия](INSTALL.ru.md)

## Build

You need Windows x64 and Visual Studio 2022 or newer (Build Tools are enough) with "Desktop development with C++". A separate WDK installation is not needed.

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

At the end the script prints the device `ReachRD Virtual Display Adapter` with status `OK`. Check that a monitor can be connected:

```powershell
.\out\vddctl.exe 1920 1080 60
```

A new monitor appears in Settings → System → Display. Press Enter to disconnect it.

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

Build the new version and run `install.ps1` again. Virtual monitors disconnect during the update.

## Remove

```powershell
powershell -ExecutionPolicy Bypass -File scripts\uninstall.ps1
```

The script removes the device, the driver package, the monitors Windows remembers from this driver, and the certificates. If you created the settings key `HKLM\SOFTWARE\ReachRD\VDD`, delete it yourself.

To switch the driver off for a while, disable `ReachRD Virtual Display Adapter` in Device Manager.

## Settings

Optional DWORD values in `HKLM\SOFTWARE\ReachRD\VDD`. They are read when the device starts, so disable and enable the device after a change.

| Value | Range | Default | Meaning |
|---|---|---|---|
| `maxMonitors` | 1 to 10 | 10 | How many monitors can be connected at once |
| `watchdog` | 1 to 60 | 3 | Seconds without a ping after which all monitors are removed |

A value outside the range is ignored.

## Problems

| What you see | What to do |
|---|---|
| The device is installed, but there is no new monitor | This is normal. A monitor exists only while a program asks for it, try `vddctl` |
| `vddctl` cannot open the driver, error 5 | Run it as administrator |
| `vddctl` cannot open the driver, another error | Check the device status in Device Manager |
| The driver refuses the monitor | Check the limits in [API](API.md#connect-a-monitor). A monitor with the same GUID may already be connected |
| `build.ps1` says that MSVC is required | Add "Desktop development with C++" in Visual Studio Installer |
| The monitor disappears after 3 seconds | The program does not send pings, see [API](API.md#watchdog) |

The driver writes a few error messages to the debug output with the prefix `rd_vdd:`. DebugView from Sysinternals shows them.
