@echo off

pushd %~dp0

if not exist "C:\Program Files (x86)\D-PDU Passthru" mkdir "C:\Program Files (x86)\D-PDU Passthru"
if not exist "C:\Program Files (x86)\D-PDU API" mkdir "C:\Program Files (x86)\D-PDU API"

echo "Copying files"
xcopy /s/y "pdu_api_root.xml" "C:\Program Files (x86)\D-PDU API"
if errorlevel 1 (
	echo Error copying DPDPU XML file
	pause
	exit
)

xcopy /s/y "DPDUPassthru.dll" "C:\Program Files (x86)\D-PDU Passthru"
if errorlevel 1 (
	echo Error copying DPDUPassthru.dll
	pause
	exit
)

xcopy /s/y "dpdu_settings.ini" "C:\Users\Public"
if errorlevel 1 (
	echo Error copying dpdu_settings.ini
	pause
	exit
)

echo Install complete!
pause