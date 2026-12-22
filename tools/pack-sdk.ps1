# Packs the YurbaEmbed SDK: yurba-embed.dll with yurba-embed-client and the C API, the DLLs that go with it, a CMake
# config and the Direct3D 11 sample, into dist\sdk\YurbaEmbed-sdk-<version>.zip. Build the presets first.
#   pack-sdk.ps1                               x64-release
#   pack-sdk.ps1 -Presets x64-release,x86-lite with the x86 DLL too
param([string[]]$Presets = @('x64-release'), [string]$Version = '', [string]$Out = '')

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$workspace = Split-Path $root
$Presets = @($Presets | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
if (-not $Out) { $Out = Join-Path $root 'dist\sdk' }
if (-not $Version) {
    $api = (Select-String -Path (Join-Path $root 'include\yurba/embed/c.h') -Pattern '#define YE_API_VERSION (\d+)').Matches[0].Groups[1].Value
    $Version = "$(Get-Date -Format 'yyyy.MM.dd')-api$api"
}

$name = "YurbaEmbed-sdk-$Version"
$stage = Join-Path $Out $name
if (Test-Path $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }

function Put([string]$from, [string]$toDir) {
    if (-not (Test-Path -LiteralPath $from)) { throw "missing: $from" }
    New-Item -ItemType Directory -Force -Path (Join-Path $stage $toDir) | Out-Null
    Copy-Item -LiteralPath $from -Destination (Join-Path $stage $toDir) -Force
}

foreach ($h in 'yurba/embed/client.h', 'yurba/embed/c.h', 'yurba/embed/json.h') { Put (Join-Path $root "include\$h") (Split-Path "include\$h") }

foreach ($preset in $Presets) {
    $cpu = if ($preset -like 'x86*') { 'x86' } else { 'x64' }
    $build = Join-Path $root "build\$preset"
    $dist = Join-Path $root "dist\$preset"
    Put (Join-Path $build 'yurba-embed-client.lib') "lib\$cpu"
    Put (Join-Path $build 'yurba-embed-dll.lib') "lib\$cpu"
    Put (Join-Path $dist 'yurba-embed.dll') "bin\$cpu"
    Put (Join-Path $dist 'yurba-embed.snapshot.bin') "bin\$cpu"
    # the DLL CRT the build put next to the DLL (Visual Studio's redist files, free to ship)
    Get-ChildItem $dist -Filter *.dll | Where-Object Name -match '^(vcruntime|msvcp)140' | ForEach-Object { Put $_.FullName "bin\$cpu" }
    if ($cpu -eq 'x64') {
        # WebGL: optional at run time, so a missing one is only reported
        foreach ($dll in (Join-Path $workspace 'deps\angle\libEGL.dll'), (Join-Path $workspace 'deps\angle\libGLESv2.dll')) {
            if (Test-Path $dll) { Put $dll "bin\$cpu" } else { Write-Host "not in the SDK (missing): $dll" }
        }
    }
}

Put (Join-Path $root 'sdk\cmake\YurbaEmbedConfig.cmake') 'cmake'
Put (Join-Path $root 'sdk\samples\CMakeLists.txt') 'samples'
Put (Join-Path $root 'samples\common.h') 'samples'
Put (Join-Path $root 'samples\d3d11\main.cpp') 'samples\d3d11'
Get-ChildItem (Join-Path $root 'samples\ui') -File | ForEach-Object { Put $_.FullName 'samples\ui' }
Put (Join-Path $root 'sdk\README.md') '.'
Put (Join-Path $root 'LICENSE') '.'
Put (Join-Path $root 'THIRD_PARTY_NOTICES.txt') '.'

$zip = Join-Path $Out "$name.zip"
if (Test-Path $zip) { Remove-Item -LiteralPath $zip -Force }
[IO.Compression.ZipFile]::CreateFromDirectory($stage, $zip, [IO.Compression.CompressionLevel]::Optimal, $true)
Write-Host ([string]::Format([Globalization.CultureInfo]::InvariantCulture, "{0}: {1:N1} MB", $zip, ((Get-Item $zip).Length / 1MB)))
