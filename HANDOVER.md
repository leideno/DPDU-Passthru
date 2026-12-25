# Handover — D-PDU Passthru

Snapshot of the project so work can resume cleanly in a later session.

## What this is
A **32-bit ISO 22900-2 (D-PDU API) → SAE J2534 / J2534-2** shim (`DPDUPassthru.dll`), built primarily for **GM Tech2Win** (Saab OG9-5 / OG9-3, K-Line, CAN, SWCAN). No vendor D-PDU installation needed: a single DLL registered via `pdu_api_root.xml` and `HKLM\SOFTWARE\WOW6432Node\D-PDU API\Root File`.

Tech2Win and J2534 interfaces are 32-bit — **always build i686 (Win32)**.

## Build & toolchain
- Local toolchain used during development: MinGW-w64 i686 at `D:\Tools\mingw32\bin` (`i686-w64-mingw32`, C++20), run from MSYS2/Cygwin bash. No Visual Studio, no PowerShell, no `.bat`/`.cmd` files required.
- CI (`.github/workflows/build.yml`) uses `msys2/setup-msys2@v2` with `MINGW32` and `make`; runs on every push and `v*` tags; builds, tests, stages, and creates the release zip.
- Makefile targets:
  - `make` → `build/DPDUPassthru.dll`, `build/DPDUConfig.exe`, `build/Install-DPDUPassthru.exe`
  - `make test` → 15 unit tests (mock J2534 in `driver/tests/`)
  - `make stage` → copy binaries into `installer/`
  - `make install` → stage, then launch `Install-DPDUPassthru.exe` (GUI: Install / Remove); `make install INSTALL_ARGS=install` does direct elevated CLI install
  - `make release_pkg` (aliases `package`, `dist`) → `D-PDU_Passthru_<GitBranch>.zip` using Windows' built-in `tar.exe` (bsdtar); no PowerShell needed
- CMake alternative: `CMakeLists.txt` (`-A Win32` for MSVC Build Tools or `MinGW Makefiles`), includes `protocol_tests` target.
- Overrides: `CXX=...`, `BUILD_VERSION=...`, `ARCH=64` (testing only; Tech2Win cannot load x64).

## Release package (6 files at zip root)
`DPDUPassthru.dll`, `DPDUConfig.exe`, `Install-DPDUPassthru.exe`, `pdu_api_root.xml`, `DPDUPassthru.ini`, `pdu.reg`. Users unzip and run `Install-DPDUPassthru.exe` (UAC requested on Install/Remove click).

## Installer (`installer/Install-DPDUPassthru.cpp`, `.rc`, `.ico`)
- Self-contained Win32 C++ GUI (no PowerShell/batch), Install / Remove / Close buttons, self-elevates via `ShellExecuteExW("runas")`.
- Install: copies DLL + config tool to `C:\Program Files (x86)\D-PDU Passthru`; backs up and appends/updates `DPDU_PASSTHRU` in `C:\Program Files (x86)\D-PDU API\pdu_api_root.xml` (removes legacy `DPDU_J2534`, preserves other vendors); sets `HKLM\SOFTWARE\WOW6432Node\D-PDU API\Root File`; creates default `%USERPROFILE%\.config\DPDUPassthru.ini` only if absent; creates desktop shortcut `D-PDU Passthru Config.lnk`.
- Remove: backs up and removes our XML entry, deletes installed files/shortcut, clears registry value if no other D-PDU entries remain; keeps user settings and log.
- CLI modes: `install [staging_dir]`, `remove`, `xml <tpl> <dst>`, `shortcut <exe> [lnk] [desc]`.

## Runtime files
- Settings: `%USERPROFILE%\.config\DPDUPassthru.ini` (`DisableTesterpresent`, `FixTesterpresentDestination`, `AutoRestartComm`, `ShowDebugWindow`, `DebugTrafficEnabled`, `TraceCloseTimeout`).
- Log: `%USERPROFILE%\DPDUPassthru.log`.
- Trace window (`driver/DebugWindow.cpp`): dedicated UI thread with message pump; RichEdit with red `✗` errors, orange `*` warnings; Export CSV / Export JSON / Clear buttons (default save dir `%USERPROFILE%`); abortable countdown (`TraceCloseTimeout`, default 10 s, `0` = keep open) started on `PDUDestruct` — click/key aborts.
- Config tool: `driver/driver-config-tool/ConfigApp.cpp` + `.rc`, black-gradient "DPDU CONFIG" icon; installer uses separate glossy 45° "D-PDU Passthru" icon (`installer/icon.png`).

## Architecture / notable design decisions
- `driver/dpdu.cpp` — all 29 ISO 22900-2 exports; `g_apiLock` protects registry, object-ID map, CLL map; stable object IDs and CLL handles; `PDUConstruct`/`PDUDestruct` lifecycle; `PDUDestroyItem` handles every allocated item type; callback dispatch with CLL/module/system fallback and tags.
- `driver/ComLogicalLink.cpp` — ComParams keyed by MDF shortname (resolved via `GetPduObjectShortname` from `PDUGetObjectId`), active/working buffers (`PDUConnect`/`UPDATEPARAM`/`RESTORE_PARAM`/`TempParamUpdate`); J2534-2 mode: `PassThruOpen("J2534-2:")`, `_PS` protocols + `SET_CONFIG J1962_PINS` (`(primary<<8)|secondary`, `SS=0` for SWCAN); fallback to J2534-1; **shared J2534 channels** (refcounted) when multiple CLLs request the same pins/baud/bus on `ERR_PIN_IN_USE`; each CLL's run loop only polls when it has active CoPs.
- `driver/ComPrimitive.cpp` + protocol subclasses — deep-copies `TxFlag` and expected-response arrays; null `pCopCtrlData` safe; ISO 22900-2 Table D.4 TxFlag mapping; `PASSTHRU_MSG.ProtocolID` uses the connected J2534 protocol ID; RawMode ISO15765 preserves 4-byte CAN ID (+ extended address) prefix; interruptible periodic TX; error events + `ForceFinish` on J2534 failure.
- `driver/j2534/shim_loader.cpp` — validates mandatory J2534 exports; `std::memcpy` typed `GetTypedProcAddress` helper avoids `-Wcast-function-type`; `auto_lock` around load/unload.
- `driver/tests/` — mock J2534 (`MockJ2534.cpp`, `pch.cpp` supplies `_PassThru*` pointers, `shim_stub.cpp` replaces `shim_loader`); 15 tests including API lifecycle, J1962_PINS mapping, shared channel, deep copy, null control data.

## Current status & live testing
- Last live Tech2Win test was against **Scanmatik SM2/SM3** (`smj2534.dll`). Recent log warnings that were fixed but **not yet re-verified on hardware** (commit `aeaf84f`):
  - `FLOW_CONTROL_FILTER failed 10, Data[0:3] must be 0x00000000..0x000007FF for an 11-bit CAN filter` → mask changed to `0` (matches any 11-bit CAN ID).
  - `SET_CONFIG J1962_PINS=0x060e failed 32, ERR_PIN_IN_USE` → retry + refcounted channel sharing for duplicate pin pairs.
- Also fixed earlier: `PDUCreateComLogicalLink` self-deadlock on `g_apiLock`, trace window created on wrong thread (own UI thread now), ISO15765 FLOW_CONTROL_FILTER sizes/ProtocolID, RawMode frame prefix, J2534-2 mode and `_PS` ProtocolID propagation.
- Known limitations (not implemented): `UniqueRespIdTable`, DoIP, J1850/SCI, CAN FD, strict P1/P2/P3 ComParam timing enforcement, MDF/CDF XML files. Tech2Win may still freeze if several menus are accessed rapidly in one session; restart Tech2Win.

## Repository hygiene
- Git remote: `DPDUPassthru` → `https://github.com/leideno/DPDU-Passthru` (branch `master`, pushed up to `aa61f6b` at last check).
- Bundled ISO/SAE standard PDFs were removed from the repo to avoid DMCA issues; `driver/docs/*.pdf` is ignored (local references only; `driver/docs/README.md` explains). They remain in earlier git history if a full history scrub is ever desired.
- `build/`, `D-PDU_Passthru_*.zip`, and `*.exe`/`*.dll`/`*.o` are gitignored.

## Where to resume
1. Pull latest on `master` (`git pull DPDUPassthru master`), verify `make clean && make && make test && make release_pkg`.
2. Build/install (`make install`) and run Tech2Win against the Scanmatik adapter; inspect `%USERPROFILE%\DPDUPassthru.log` for remaining J2534 errors.
3. If pin conflicts persist on real hardware, next architectural step is a single shared J2534 channel with one owner CLL dispatching CoPs/events for all CLLs on that pin pair (current refcounted sharing assumes CLLs don't run concurrent CoPs on the same channel).
4. Push with `git push DPDUPassthru master`; cut a release by pushing a `v*` tag and attaching `D-PDU_Passthru_<branch>.zip` (or adding `upload-artifact`/`gh-release` steps to CI).
