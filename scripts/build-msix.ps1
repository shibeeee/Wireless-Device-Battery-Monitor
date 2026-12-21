# Builds dist\BatteryHub-<version>.msix for the Microsoft Store from the already built BatteryHub.exe.
# The Store signs the package itself, so the .msix is left unsigned. To install it locally for a test,
# sign a copy with a trusted test certificate (see msix\README.md).
#
#   scripts\build-msix.ps1 -Version 1.1.3
# Identity values default to the Partner Center product "BatteryHub - Wireless Battery Monitor".
param(
    [Parameter(Mandatory)][string]$Version,
    [string]$IdentityName = 'KrisgfxDevelopment.BatteryHub-WirelessBatteryMonit',
    [string]$Publisher = 'CN=82EFC841-A234-4556-AAF8-559D90E299AC',
    [string]$PublisherDisplayName = 'Krisgfx Development',
    [string]$DisplayName = 'BatteryHub - Wireless Battery Monitor'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

if ($Version -notmatch '^\d+\.\d+\.\d+$') { throw "Version must look like 1.1.3" }
$msixVersion = "$Version.0"  # MSIX wants four parts; the Store requires the last one to be 0

& (Join-Path $root 'scripts\verify-windows-version.ps1') -ExpectedVersion $Version

$makeappx = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\makeappx.exe" -ErrorAction SilentlyContinue |
    Sort-Object FullName | Select-Object -Last 1
if (-not $makeappx) { throw "makeappx.exe not found: install the Windows 10/11 SDK." }

$hsc = Join-Path $root 'third_party\headsetcontrol\headsetcontrol.exe'
if (-not (Test-Path $hsc)) { throw "HeadsetControl missing: run installer\build-installer.ps1 once (it downloads it)." }

$stage = Join-Path $root 'build\msix'
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force (Join-Path $stage 'Assets') | Out-Null

Copy-Item (Join-Path $root 'BatteryHub.exe') $stage
Copy-Item $hsc $stage
Copy-Item (Join-Path $root 'LICENSE') (Join-Path $stage 'LICENSE.txt')
Copy-Item (Join-Path $root 'installer\THIRD_PARTY_NOTICES.txt') $stage
Copy-Item (Join-Path $root 'msix\Assets\*.png') (Join-Path $stage 'Assets')

$manifest = Get-Content (Join-Path $root 'msix\AppxManifest.xml') -Raw
$values = @{ IdentityName = $IdentityName; Publisher = $Publisher; Version = $msixVersion;
             DisplayName = $DisplayName; PublisherDisplayName = $PublisherDisplayName }
foreach ($k in $values.Keys) { $manifest = $manifest.Replace("{{$k}}", [Security.SecurityElement]::Escape($values[$k])) }
if ($manifest -match '\{\{') { throw "Unfilled value in AppxManifest.xml" }
[IO.File]::WriteAllText((Join-Path $stage 'AppxManifest.xml'), $manifest, (New-Object Text.UTF8Encoding $false))

New-Item -ItemType Directory -Force (Join-Path $root 'dist') | Out-Null
$out = Join-Path $root "dist\BatteryHub-$Version.msix"
if (Test-Path $out) { Remove-Item $out -Force }
& $makeappx.FullName pack /d $stage /p $out /o
if ($LASTEXITCODE -ne 0) { throw "makeappx failed." }
Write-Host "Done: $out (version $msixVersion, unsigned; upload it in Partner Center)"
