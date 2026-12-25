# dpdu-passthru
D-PDU API driver for J2534 compatible devices. Currently supports only GM Tech2Win software.

# Currently working
* Any J2534 compatible interface with K-Line support (pin 7)
* Tested with:
  * XHorse Mini-VCI J2534
  * Mongoose Pro JLR
  * Mongoose Pro GM II
  * Scanmatik 2 Pro
  * Mongoose adapters are recommended
* Tech2Win
  * Saab OG9-5 with K-Line diagnostics (pre-2006 year models).
  * Saab OG9-3 2002
  * NOTE: The pins 7 and 8 of the DLC need to be shorted in order to access all diagnostic units in Saab OG9-5/OG9-3
* Protocols
  * ISO14230: Almost all Saab OG9-5/OG9-3 modules use this protocol
  * KW82: OG9-3 and old OG9-5 (pre MY2000?) SRS modules use this protocol
    * NOTE: So far tested only with OG9-3 2002 and Mongoose Pro JLR. XHorse Mini-VCI does not work. 

# Todo
* Test more with real cars
* Find out why Saab 9-5 post-2006 fails communication with DICE through the K-Line 
* ISO15765 / CAN support

# Known issues
* T2Win will sometimes freeze if several T2Win menus are accessed in one session. There is no known workaround other than restarting T2Win each time when different menus are accessed.

# Instructions
## Prerequisities
* No Visual Studio installation required (MinGW-w64 builds a self-contained DLL with no extra runtime dependencies).

## Install
1. Dowload latest release: https://github.com/JohnJocke/dpdu-passthru/releases
1. Unzip package and run install.bat as administrator

## Configuration
* Installer uses recommended settings for Saab OG9-5/OG9-3
* Settings file can be found from C:\Users\Public\dpdu_settings.ini
*  Settings:
   * DisableTesterpresent: Set to 1 to disable sending testerpresent messages to the ECU
   * FixTesterpresentDestination: Set to 1 if D-PDU host sends testerpresent messages to wrong destination
   * AutoRestartComm: Set to 1 to automatically restart communication to correct destination
    
## Build
Requires a C++20 compiler; MinGW-w64 (32-bit) is the default and recommended toolchain because
Tech2Win and J2534 interfaces are 32-bit.

1. Install MSYS2 and the 32-bit MinGW toolchain:
   `pacman -S mingw-w64-i686-gcc make`
2. From the repository root (in the MSYS2 MINGW32 shell):
   * `make` — builds `build/driver.dll` and `build/ConfigApp.exe` (settings editor)
   * `make test` — builds and runs the unit tests
   * `make stage` — copies `build/driver.dll` and `build/ConfigApp.exe` to `installer/` (for packaging)
   * `make install` — stages the files, then runs the elevated installer (UAC prompt) to install the driver, update the D-PDU root XML with a backup, and create a desktop shortcut to the config tool
3. Alternatively, run `installer/install.bat` as administrator directly.

CMake is also provided as an alternative:
`cmake -S . -B build -A Win32 && cmake --build build --config Release` (MSVC Build Tools)
or `cmake -S . -B build -G "MinGW Makefiles"` in the MINGW32 shell.
Use `ARCH=64 make` (or a 64-bit CMake generator) only for testing; Tech2Win requires a 32-bit DLL.


