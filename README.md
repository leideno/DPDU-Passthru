# D-PDU Passthru

A 32-bit **ISO 22900-2 (D-PDU API)** to **SAE J2534** shim. It lets D-PDU diagnostic applications talk to J2534-compatible pass-thru interfaces by implementing the D-PDU API in a standalone `DPDUPassthru.dll`.

The primary validated host is **GM Tech2Win**, but the implementation follows ISO 22900-2 and SAE J2534-1/-2 rather than hard-coding Tech2Win behaviour.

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
2. Run `Install-DPDUPassthru.exe` (UAC elevation is requested on click), or use `make install` from an Elevated Command Prompt (Right click -> Run as Administrator).

The installer (`Install-DPDUPassthru.exe`)
* Installs `DPDUPassthru.dll` and `DPDUConfig.exe` to `C:\Program Files (x86)\D-PDU Passthru`.
* Appends/updates the `DPDU_PASSTHRU` entry in `C:\Program Files (x86)\D-PDU API\pdu_api_root.xml` **with a timestamped backup**, preserving other vendors' entries and removing stale `DPDU_J2534` entries.
* Sets `HKLM\SOFTWARE\WOW6432Node\D-PDU API\Root File`.
* Creates a default `%USERPROFILE%\.config\DPDUPassthru.ini` only if none exists (your settings are preserved on upgrades).
* Creates a **D-PDU Passthru Config** desktop shortcut.
  
## Configuration

Settings live in `%USERPROFILE%\.config\DPDUPassthru.ini` and can be edited manually or with the **D-PDU Passthru Config** utility:

| Setting | Default | Meaning |
|---|---|---|
| `DisableTesterpresent` | `0` | `1` = simulate tester-present responses locally instead of sending them to the ECU |
| `FixTesterpresentDestination` | `1` | `1` = redirect tester-present messages to the active ECU address |
| `AutoRestartComm` | `1` | `1` = restart communication automatically when the destination address changes |
| `ShowDebugWindow` | `1` | Show the trace window |
| `DebugTrafficEnabled` | `0` | `1` = also log raw RX/TX hex to `DPDUPassthru.log` |
| `TraceCloseTimeout` | `10` | Seconds the trace window stays open after the D-PDU session ends; `0` = keep open; click the window or press a key to cancel the countdown |

### Trace window
* Errors are prefixed with a red **✗**, warnings with an orange **\***.
* **Export CSV** / **Export JSON** save the structured trace (`timestamp, level, message`) to `%USERPROFILE%`; **Clear** empties the view.
* Full activity log: `%USERPROFILE%\DPDUPassthru.log`.

Vehicle note: Some vehicles will require **OBD-II 7 and 8 Pins** connected to reach all diagnostic modules. Mainly Saab but may include GM/Holden vehicles too.

## Build

MinGW-w64 i686 is the default toolchain and produces a self-contained DLL (C/C++ runtime linked statically; only Windows system DLL dependencies). Download it [here:](https://github.com/brechtsanders/winlibs_mingw/releases/download/16.2.0posix-23.1.3-14.0.0-ucrt-r3/winlibs-i686-posix-dwarf-gcc-16.2.0-mingw-w64ucrt-14.0.0-r3.7z) or,

```bash
# MSYS2 MinGW 32-bit shell
pacman -S mingw-w64-i686-gcc make
make            # build/DPDUPassthru.dll + build/DPDUConfig.exe
make test       # 14 unit tests
make stage      # copy binaries into installer/ (for packaging)
make release_pkg # D-PDU_Passthru_<branch>.zip with all release files
make install    # launch Install-DPDUPassthru.exe (GUI)
```

`ARCH=64 make` builds a 64-bit DLL for testing only — Tech2Win cannot load it.

CMake is also available as an alternative:
```
cmake -S . -B build -A Win32 && cmake --build build --config Release   # MSVC Build Tools
cmake -S . -B build -G "MinGW Makefiles"                              # MSYS2 MINGW32
```

## Known issues

* Some J2534 drivers (and certain ECU/power wiring setups) may reject non-default pin pairs even with `J1962_PINS`; check `DPDUPassthru.log` for the driver's exact error text.
* Tech2Win can still freeze if several menus are opened in rapid succession in one session; restarting Tech2Win resolves it.
