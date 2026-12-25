@echo off

pushd %~dp0

if not exist "C:\Program Files (x86)\dpdu_j2534" mkdir "C:\Program Files (x86)\dpdu_j2534"
if not exist "C:\Program Files (x86)\D-PDU API" mkdir "C:\Program Files (x86)\D-PDU API"

echo "Adding registry entry"
regedit /s pdu.reg

echo "Updating D-PDU API root XML (existing file will be backed up)"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install_xml.ps1"
if errorlevel 1 (
	echo Error updating DPDPU XML file
	pause
	exit /b 1
)

echo "Copying files"
xcopy /s/y "driver.dll" "C:\Program Files (x86)\dpdu_j2534"
if errorlevel 1 (
	echo Error copying driver.dll
	pause
	exit /b 1
)

xcopy /s/y "ConfigApp.exe" "C:\Program Files (x86)\dpdu_j2534"
if errorlevel 1 (
	echo Error copying ConfigApp.exe
	pause
	exit /b 1
)

if not exist "C:\Users\Public\dpdu_settings.ini" (
	xcopy /s/y "dpdu_settings.ini" "C:\Users\Public"
	if errorlevel 1 (
		echo Error copying dpdu_settings.ini
		pause
		exit /b 1
	)
)

echo Install complete!
pause
