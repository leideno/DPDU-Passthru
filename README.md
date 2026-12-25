# D-PDU Passthru

A 32-bit **ISO 22900-2 (D-PDU API)** to **SAE J2534** shim. It lets D-PDU diagnostic applications talk to J2534-compatible pass-thru interfaces by implementing the D-PDU API in a standalone `driver.dll` with no vendor D-PDU installation required.

The primary validated host is **GM Tech2Win** (Saab OG9-5 / OG9-3), but the implementation follows ISO 22900-2 and SAE J2534-1/-2 rather than hard-coding Tech2Win behaviour.

## Status

| Area | State |
|---|---|
| D-PDU API (29 exports) | Implemented: construct/destruct, modules, resources, CLLs, ComParams (active/working buffers), CoPs, event queue/callbacks, IOCTLs |
| K-Line / ISO14230 / ISO9141 / KW82 | Working with Tech2Win on real vehicles (Fast Init, Five-Baud Init, tester-present workarounds) |
| CAN / ISO15765 / Single-Wire CAN | Implemented with J2534-2 pin selection; real-hardware validation in progress |
| J2534-2 pin selection (`_PS` + `J1962_PINS`) | Implemented for dual-wire CAN (6/14, 3/11, 12/13, …), SWCAN (pin 1) and non-default K-Line pins; falls back to J2534-1 defaults |
| Trace & config tools | Dedicated trace window with error/warning highlighting, CSV/JSON export, abortable auto-close; GUI settings editor with desktop shortcut |
| Not implemented | `UniqueRespIdTable`, DoIP, J1850/SCI, CAN FD, strict P1/P2/P3 timing enforcement, shipping MDF/CDF XML files |

J2534 implementations differ in which protocols, filters and pin mappings they support; the trace log reports any rejected J2534 call along with the driver's error text.

## Supported interfaces

Any 32-bit J2534 interface with K-Line (pin 7) support; J2534-2 `_PS` pin-switching is used when available. Tested with:

* Mongoose Pro GM II / Mongoose Pro JLR (recommended)
* Scanmatik SM2 Pro / SM3 (`J1962_PINS` pin switching supported)
* XHorse Mini-VCI J2534

> **32-bit only:** Tech2Win and J2534 pass-thru drivers are 32-bit, so the shim must be built as a 32-bit DLL even on 64-bit Windows.

## Install

1. Download a release zip or build locally (see below).
2. Run `install_tools.exe` (or `install.bat`) to open the installer window with **Install** and **Remove** buttons (UAC elevation is requested on click), or use `make install` for a direct elevated install.

The installer (`install_tools.exe`, no PowerShell required):
* Installs `driver.dll` and `ConfigApp.exe` to `C:\Program Files (x86)\D-PDU Passthru`.
* Appends/updates the `DPDU_PASSTHRU` entry in `C:\Program Files (x86)\D-PDU API\pdu_api_root.xml` **with a timestamped backup**, preserving other vendors' entries and removing stale `DPDU_J2534` entries.
* Sets `HKLM\SOFTWARE\WOW6432Node\D-PDU API\Root File`.
* Creates a default `C:\Users\Public\dpdu_settings.ini` only if none exists (your settings are preserved on upgrades).
* Creates a **D-PDU Passthru Config** desktop shortcut.
* **Remove** deletes the installed files and shortcut, removes our XML entry (with backup), and clears the registry value when no other D-PDU entries remain. Settings and logs in `C:\Users\Public` are kept.

## Configuration

Settings live in `C:\Users\Public\dpdu_settings.ini` and can be edited with the **D-PDU Passthru Config** desktop utility:

| Setting | Default | Meaning |
|---|---|---|
| `DisableTesterpresent` | `0` | `1` = simulate tester-present responses locally instead of sending them to the ECU |
| `FixTesterpresentDestination` | `1` | `1` = redirect tester-present messages to the active ECU address |
| `AutoRestartComm` | `1` | `1` = restart communication automatically when the destination address changes |
| `ShowDebugWindow` | `1` | Show the trace window |
| `DebugTrafficEnabled` | `0` | `1` = also log raw RX/TX hex to `dpdu_activity.log` |
| `TraceCloseTimeout` | `10` | Seconds the trace window stays open after the D-PDU session ends; `0` = keep open; click the window or press a key to cancel the countdown |

### Trace window
* Errors are prefixed with a red **✗**, warnings with an orange **✓**.
* **Export CSV** / **Export JSON** save the structured trace (`timestamp, level, message`) from `C:\Users\Public`; **Clear** empties the view.
* Full activity log: `C:\Users\Public\dpdu_activity.log`.
* Vehicle notes: on Saab OG9-5 / OG9-3, DLC pins **7 and 8 must be shorted** to reach all diagnostic modules.

## Build

No Visual Studio installation is required. MinGW-w64 i686 is the default toolchain and produces a self-contained DLL (C/C++ runtime linked statically; only Windows system DLL dependencies).

```bash
# MSYS2 MinGW 32-bit shell
pacman -S mingw-w64-i686-gcc make
make            # build/driver.dll + build/ConfigApp.exe
make test       # 14 unit tests
make stage      # copy binaries into installer/ (for packaging)
make install    # stage + run elevated installer (UAC prompt)
```

`ARCH=64 make` builds a 64-bit DLL for testing only — Tech2Win cannot load it.

CMake is also available as an alternative:
```
cmake -S . -B build -A Win32 && cmake --build build --config Release   # MSVC Build Tools
cmake -S . -B build -G "MinGW Makefiles"                              # MSYS2 MINGW32
```

## Known issues

* Some J2534 drivers (and certain ECU/power wiring setups) may reject non-default pin pairs even with `J1962_PINS`; check `dpdu_activity.log` for the driver's exact error text.
* Tech2Win can still freeze if several menus are opened in rapid succession in one session; restarting Tech2Win resolves it.
