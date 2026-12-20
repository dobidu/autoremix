# Assemble one AutoRemix release zip (Windows).
#
#   tools/package.ps1 -Variant windows|windows-gpu -Artefacts <dir> -Version <label> -Out <dir>
#
# Each plugin format already carries onnxruntime.dll (see autoremix_bundle_ort
# in plugin/CMakeLists.txt); this script copies the formats and licence files.
param(
    [Parameter(Mandatory = $true)][string]$Variant,
    [Parameter(Mandatory = $true)][string]$Artefacts,
    [Parameter(Mandatory = $true)][string]$Version,
    [Parameter(Mandatory = $true)][string]$Out
)
$ErrorActionPreference = 'Stop'

$root = Resolve-Path (Join-Path $PSScriptRoot '..')
$name = "AutoRemix-$Variant"
$dest = Join-Path $Out $name

if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
New-Item -ItemType Directory -Force -Path $dest | Out-Null

Copy-Item -Recurse (Join-Path $Artefacts 'VST3\AutoRemix.vst3') $dest
Copy-Item -Recurse (Join-Path $Artefacts 'LV2\AutoRemix.lv2') $dest
New-Item -ItemType Directory -Force -Path (Join-Path $dest 'Standalone') | Out-Null
Copy-Item -Recurse (Join-Path $Artefacts 'Standalone\*') (Join-Path $dest 'Standalone')

foreach ($f in 'README.md', 'LICENSE', 'THIRD_PARTY_NOTICES.md') {
    Copy-Item (Join-Path $root $f) $dest
}
Copy-Item -Recurse (Join-Path $root 'licenses') $dest

$zip = Join-Path $Out "$name-$Version.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Compress-Archive -Path $dest -DestinationPath $zip
Write-Output $zip
