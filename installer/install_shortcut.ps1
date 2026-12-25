# Creates a desktop shortcut to the D-PDU Passthru configuration utility.
$ErrorActionPreference = 'Stop'

$target = 'C:\Program Files (x86)\D-PDU Passthru\ConfigApp.exe'
$desktop = [Environment]::GetFolderPath('Desktop')
if (-not (Test-Path -LiteralPath $target)) {
    Write-Host "Config tool not found at $target; skipping desktop shortcut."
    exit 0
}

$shortcutPath = Join-Path $desktop 'D-PDU Passthru Config.lnk'
$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut($shortcutPath)
$shortcut.TargetPath = $target
$shortcut.WorkingDirectory = Split-Path -Parent $target
$shortcut.Description = 'D-PDU Passthru Configuration'
$shortcut.Save()
Write-Host "Created desktop shortcut: $shortcutPath"
