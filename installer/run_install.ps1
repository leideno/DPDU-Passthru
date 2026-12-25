# Launches install.bat elevated (UAC) for `make install`.
param([string]$InstallBat = (Join-Path $PSScriptRoot 'install.bat'))

$ErrorActionPreference = 'Stop'
$argList = '/c', "`"$InstallBat`"", 'quiet'
$process = Start-Process -FilePath 'cmd.exe' -ArgumentList $argList -Verb RunAs -Wait -PassThru
if ($process.ExitCode -ne 0) {
    throw "Installer failed with exit code $($process.ExitCode)"
}
Write-Host 'Driver installed.'
