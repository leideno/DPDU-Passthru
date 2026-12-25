# Updates the D-PDU API root description file without clobbering other entries.
# Backs up the existing file first, then appends (or replaces) the DPDU_PASSTHRU entry.
param(
    [string]$Template = (Join-Path $PSScriptRoot 'pdu_api_root.xml'),
    [string]$Target   = 'C:\Program Files (x86)\D-PDU API\pdu_api_root.xml'
)

$ErrorActionPreference = 'Stop'

$targetDir = Split-Path -Parent $Target
if (-not (Test-Path -LiteralPath $targetDir)) {
    New-Item -ItemType Directory -Path $targetDir -Force | Out-Null
}

# Load our entry from the shipped template.
$templateDoc = New-Object System.Xml.XmlDocument
$templateDoc.PreserveWhitespace = $true
$templateDoc.Load($Template)
$newEntry = $templateDoc.DocumentElement.SelectSingleNode('MVCI_PDU_API')
if ($null -eq $newEntry) {
    throw "Template '$Template' contains no MVCI_PDU_API element."
}
$shortName = $newEntry.SelectSingleNode('SHORT_NAME').InnerText

if (-not (Test-Path -LiteralPath $Target)) {
    Copy-Item -LiteralPath $Template -Destination $Target
    Write-Host "Created $Target"
    exit 0
}

# Keep a timestamped backup of the previous root file.
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$backup = "$Target.bak.$stamp"
Copy-Item -LiteralPath $Target -Destination $backup
Write-Host "Backed up existing root file to $backup"

$doc = New-Object System.Xml.XmlDocument
$doc.Load($Target)
$root = $doc.DocumentElement
if ($root.Name -ne 'MVCI_PDU_API_ROOT') {
    throw "Unexpected root element '$($root.Name)' in '$Target'."
}

# Avoid duplicate/stale entries when reinstalling (including the old DPDU_J2534 short name).
$existingEntries = @($root.SelectNodes('MVCI_PDU_API'))
foreach ($node in $existingEntries) {
    $nameNode = $node.SelectSingleNode('SHORT_NAME')
    if ($null -ne $nameNode -and ($nameNode.InnerText -eq $shortName -or $nameNode.InnerText -eq 'DPDU_J2534')) {
        [void]$root.RemoveChild($node)
    }
}

[void]$root.AppendChild($doc.ImportNode($newEntry, $true))

# Write back with consistent indentation (the original file is preserved in the backup).
$settings = New-Object System.Xml.XmlWriterSettings
$settings.Indent = $true
$settings.IndentChars = '  '
$settings.NewLineChars = "`r`n"
$settings.Encoding = New-Object System.Text.UTF8Encoding($false)
$writer = [System.Xml.XmlWriter]::Create($Target, $settings)
try {
    $doc.Save($writer)
}
finally {
    $writer.Close()
}
Write-Host "Appended/updated '$shortName' entry in $Target"
