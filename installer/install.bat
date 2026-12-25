@echo off
setlocal

set QUIET=0
if /i "%~1"=="quiet" set QUIET=1

pushd %~dp0

if not exist "C:\Program Files (x86)\D-PDU Passthru" mkdir "C:\Program Files (x86)\D-PDU Passthru"
if not exist "C:\Program Files (x86)\D-PDU API" mkdir "C:\Program Files (x86)\D-PDU API"

echo "Adding registry entry"
regedit /s pdu.reg

echo "Updating D-PDU API root XML (existing file will be backed up)"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install_xml.ps1"
if errorlevel 1 (
	echo Error updating DPDPU XML file
	goto :fail
)

echo "Copying files"
xcopy /s/y "driver.dll" "C:\Program Files (x86)\D-PDU Passthru"
if errorlevel 1 (
	echo Error copying driver.dll
	goto :fail
)

xcopy /s/y "ConfigApp.exe" "C:\Program Files (x86)\D-PDU Passthru"
if errorlevel 1 (
	echo Error copying ConfigApp.exe
	goto :fail
)

if not exist "C:\Users\Public\dpdu_settings.ini" (
	xcopy /s/y "dpdu_settings.ini" "C:\Users\Public"
	if errorlevel 1 (
		echo Error copying dpdu_settings.ini
		goto :fail
	)
)

echo "Creating desktop shortcut"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install_shortcut.ps1"

echo Install complete!
if "%QUIET%"=="0" pause
exit /b 0

:fail
if "%QUIET%"=="0" pause
exit /b 1
