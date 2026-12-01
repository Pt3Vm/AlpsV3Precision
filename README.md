# AlpsV3Precision

Windows 11 x64 KMDF upper-filter driver that bridges an **ALPS v3 (Pinnacle)** PS/2 touchpad (`ACPI\SNYALP0501` / `*ALP0501` / `ACPI\ALP0501`, tested on **Sony VAIO VPCEJ** with `E6=00 00 64`, `E7=73 02 64`, `EC=88 07 9D`) to a native **Windows Precision Touchpad (PTP)** using Microsoft's **Virtual HID Framework (`vhf.sys`)**.

## Features

- Native Windows 11 Precision Touchpad support: smooth cursor tracking, tap-to-click, 2-finger scroll, pinch-to-zoom, and 2-finger navigation gestures.
- Discrete physical Left & Right buttons routed through a standard HID Mouse Top-Level Collection (`Report ID 6`, `mouhid.sys`) so press-and-hold and click-dragging work reliably alongside PTP gestures.
- 1-finger fixed-point speed-adaptive smoothing, pressure hysteresis (`ON=22`, `OFF=8`), 1-frame `2 -> 1` transition jump debounce, and calibrated X edge symmetry (`104..1852 -> 95..1905`) for edge-dragging.
- Sleep/resume (`D0Exit` / `D0Entry`) hardware re-initialization.

## Project Files

- `AlpsPtpBridge.vcxproj` / `AlpsPtpBridge.sln` — WDK KMDF driver project (`x64`).
- `Driver.h` / `Driver.c` — `DriverEntry`, PnP/Power callbacks (`PrepareHardware`, `ReleaseHardware`, `D0Entry`, `D0Exit`), VHF lifecycle (`VhfCreate`, `VhfStart`, `VhfDelete`), `GetFeature` / `SetFeature` handlers, and registry diagnostics.
- `Ps2Filter.c` — `i8042prt` upper filter hooks (`IOCTL_INTERNAL_MOUSE_CONNECT`, `IOCTL_INTERNAL_I8042_HOOK_MOUSE`), synchronous PS/2 command transport (`IOCTL_INTERNAL_I8042_MOUSE_WRITE_BUFFER`), `DIRQL` 6-byte frame assembler + lock-free ring buffer, and `DISPATCH_LEVEL` packet DPC.
- `AlpsV3.h` / `AlpsV3.c` — ALPS v3 Pinnacle `E6`/`E7`/`EC` identification, command-mode register initialization, 6-byte single-touch and Semi-MT bitmap decoding, 1-finger precision filter, and button/contact state machine.
- `HidDescriptor.h` — Windows Precision Touchpad HID Report Descriptor (`64.00 mm × 44.80 mm`, `2000 × 1400` logical range, 2 contacts, `Button Type = 2` discrete, Input Mode, Selective Reporting, 256-byte THQA blob) + HID Mouse collection (`Report ID 6`).
- `AlpsPtpBridge.inf` — Matches `ACPI\SNYALP0501`, `*ALP0501`, `ACPI\ALP0501`, inherits `msmouse.inf` (`PS2_Inst`), attaches `UpperFilters = "vhf","AlpsPtpBridge"` above `i8042prt`, and sets `EnableWheelDetection = 0`.
- `install_test_driver.ps1` — Enables `testsigning`, creates/trusts a local self-signed test certificate, signs `.sys` and `.cat`, and installs via `pnputil`.
- `scripts/` — Pre-signed package installation and diagnostics helpers (`Install_As_Admin.bat`, `Install_Debug_As_Admin.bat`, `install_driver.ps1`, `install_debug_driver.ps1`, `show_diagnostics.ps1`).

## Prerequisites & Build

Requires Visual Studio 2022 (v143 toolset) + **Windows Driver Kit (WDK) for Windows 11** (`vhf.h`, `ntdd8042.h`, `kbdmou.h`, `vhfkm.lib`, `inf2cat.exe`, `signtool.exe`).

```powershell
# From a Developer PowerShell / Command Prompt for VS 2022:
msbuild AlpsPtpBridge.sln /p:Configuration=Release /p:Platform=x64
```

## Installation (Test Mode Required)

Because Windows 11 x64 enforces Kernel-Mode Code Signing and this project does not ship an EV/Microsoft-attestation-signed binary, **Test Signing mode (`bcdedit /set testsigning on`) and disabled Secure Boot** are required to load locally signed `.sys` builds.

Run PowerShell as Administrator in the repository root (if building from source):

```powershell
.\install_test_driver.ps1 -Configuration Release
```

Or, when installing from a pre-built release archive, run `Install_As_Admin.bat` (or `Install_Debug_As_Admin.bat` for kernel debug logs) as Administrator. Check runtime state afterwards with `scripts\show_diagnostics.ps1`.

Reboot when prompted to activate `testsigning` and start the filter driver.

## Known Hardware Limitations

- ALPS v3 Pinnacle is a **Semi-MT** sensor: in 2-finger mode it reports one full `(X, Y)` coordinate plus a coarse **15 × 11 bit** axis-projection bitmap rather than two independent finger points. Diagonal/crossed 2-finger scrolling can feel slightly stepped compared to modern Full-MT I2C/SPI touchpads.
- Windows 11 Settings unconditionally shows 3- and 4-finger gesture options for Precision Touchpads even though the driver reports `Contact Count Maximum = 2`.

## License

Licensed under the [MIT License](LICENSE).
