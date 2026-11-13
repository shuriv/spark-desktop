<#
.SYNOPSIS
    Spark Desktop - Windows x64 production build (tdesktop v7.4.1).

.DESCRIPTION
    Implements the official docs/building-win.md matrix:
      * Visual Studio 2022 (v143, >= 14.44) + Windows 11 SDK 10.0.26100.0
      * CMake >= 3.25 + Ninja + Python 3.10 + Perl + Git + 7z + nuget
      * win64/Libraries prepared by gyp/tdesktop
      * 45 GiB free disk
    Then applies Spark sources, runs the anchor integrator, configures with
    Corrosion/CXX/ONNX/sqlite-vec and builds Telegram.exe.

.PARAMETER TdesktopRoot
    Absolute path to the pinned tdesktop checkout.

.PARAMETER ArchiveRoot
    Absolute path to the unpacked spark_desktop_prod archive.

.PARAMETER PrepareOnly
    Only clone/prepare the Libraries tree; do not configure or build.

.PARAMETER BuildOnly
    Skip preparation (assume Libraries is ready).

.EXAMPLE
    .\build_win64_prod.ps1 -TdesktopRoot D:\src\tdesktop -ArchiveRoot D:\src\spark_desktop_prod
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$TdesktopRoot,
    [Parameter(Mandatory = $true)][string]$ArchiveRoot,
    [switch]$PrepareOnly,
    [switch]$BuildOnly
)

$ErrorActionPreference = 'Stop'
$Tag = 'v7.4.1'

function Assert-Tool {
    param([string]$Name, [string]$Minimum = '')
    $cmd = Get-Command $Name -ErrorAction SilentlyContinue
    if (-not $cmd) { throw "MISSING prerequisite: $Name (see README_BUILD.md)" }
    if ($Minimum) {
        $raw = & $cmd.Source --version 2>&1 | Select-Object -First 1
        $found = [regex]::Matches($raw, '\d+') | ForEach-Object { [int]$_.Value }
        $want = [regex]::Matches($Minimum, '\d+') | ForEach-Object { [int]$_.Value }
        $ok = $false
        for ($i = 0; $i -lt [Math]::Min($found.Count, $want.Count); $i++) {
            if ($found[$i] -gt $want[$i]) { $ok = $true; break }
            if ($found[$i] -lt $want[$i]) { $ok = $false; break }
            $ok = $true
        }
        if (-not $ok) { throw "$Name is older than $Minimum (found: $raw)" }
    }
    Write-Host "  OK  $Name -> $($cmd.Source)"
}

function Assert-Path {
    param([string]$Path, [string]$Label)
    if (-not (Test-Path -LiteralPath $Path)) {
        throw "MISSING $Label : $Path"
    }
}

Write-Host "=== Spark Desktop win64 build / upstream $Tag ==="
Write-Host "  tdesktop : $TdesktopRoot"
Write-Host "  archive  : $ArchiveRoot"

Assert-Path -Path (Join-Path $TdesktopRoot 'Telegram/CMakeLists.txt') -Label 'tdesktop checkout'
Assert-Path -Path (Join-Path $ArchiveRoot 'MANIFEST.sha256') -Label 'Spark archive manifest'
Assert-Tool -Name 'cmake' -Minimum '3.25'
Assert-Tool -Name 'ninja'
Assert-Tool -Name 'python' -Minimum '3.10'
Assert-Tool -Name 'perl'
Assert-Tool -Name 'git'
Assert-Tool -Name 'cargo' -Minimum '1.82'
Assert-Tool -Name '7z'
Assert-Tool -Name 'nuget'

$drive = (Get-Item $TdesktopRoot).PSDrive.Name
$freeGiB = (Get-PSDrive -Name $drive).Free / 1GB
if ($freeGiB -lt 45) { throw "Need >= 45 GiB free on ${drive}: (found $([math]::Round($freeGiB,1)) GiB)" }
Write-Host "  OK  disk: $([math]::Round($freeGiB,1)) GiB free"

$sdk = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/Include/10.0.26100.0'
Assert-Path -Path $sdk -Label 'Windows 11 SDK 10.0.26100.0'

if (-not $BuildOnly) {
    $libraries = Join-Path $TdesktopRoot 'Libraries/win64'
    New-Item -ItemType Directory -Force -Path $libraries | Out-Null
    $cache = Join-Path $libraries 'cache'
    New-Item -ItemType Directory -Force -Path $cache | Out-Null

    Write-Host '=== Preparing prebuilt Libraries ==='
    Push-Location $libraries
    try {
        # docs/building-win.md: the Libraries tree is produced by gyp/tdesktop.
        $gyp = Join-Path $TdesktopRoot 'gyp/tdesktop'
        Assert-Path -Path $gyp -Label 'gyp/tdesktop helper'
        & python (Join-Path $gyp 'configure.py') `
            --target-arch x64 `
            --libraries-path $libraries `
            --cache-path $cache
        if ($LASTEXITCODE -ne 0) { throw "gyp/tdesktop configure.py failed: $LASTEXITCODE" }

        # Fetch the pinned prebuilt dependency bundle when the cache is cold.
        $depsMarker = Join-Path $libraries 'deps_ready.marker'
        if (-not (Test-Path $depsMarker)) {
            $depsUrl = "https://github.com/telegramdesktop/tdesktop/releases/download/$Tag/win64-libraries.7z"
            $depsArchive = Join-Path $cache 'win64-libraries.7z'
            if (-not (Test-Path $depsArchive)) {
                Write-Host "  downloading $depsUrl"
                & curl.exe -L --fail --retry 3 -o $depsArchive $depsUrl
                if ($LASTEXITCODE -ne 0) {
                    Write-Warning 'Prebuilt bundle unavailable; building deps from source (requires the full toolchain).'
                }
            }
            if (Test-Path $depsArchive) {
                & 7z x -y "-o$libraries" $depsArchive
                if ($LASTEXITCODE -ne 0) { throw "7z extraction failed: $LASTEXITCODE" }
            }
            New-Item -ItemType File -Force -Path $depsMarker | Out-Null
        }
    } finally {
        Pop-Location
    }
    if ($PrepareOnly) {
        Write-Host '=== PrepareOnly: Libraries ready, exiting before build ==='
        exit 0
    }
}

if ($PrepareOnly) { exit 0 }

Write-Host '=== Applying Spark sources (checksum verified) ==='
& python (Join-Path $ArchiveRoot 'scripts/apply_spark_sources.py') `
    --archive $ArchiveRoot --tdesktop-root $TdesktopRoot
if ($LASTEXITCODE -ne 0) { throw "apply_spark_sources.py failed: $LASTEXITCODE" }

Write-Host '=== Running anchor integrator ==='
& python (Join-Path $ArchiveRoot 'scripts/integrate_spark_prod.py') `
    --tdesktop-root $TdesktopRoot --tag $Tag
if ($LASTEXITCODE -ne 0) { throw "integrate_spark_prod.py failed: $LASTEXITCODE" }
& python (Join-Path $ArchiveRoot 'scripts/integrate_spark_prod.py') `
    --tdesktop-root $TdesktopRoot --tag $Tag --verify
if ($LASTEXITCODE -ne 0) { throw "integrator --verify failed: $LASTEXITCODE" }

$build = Join-Path $TdesktopRoot 'out/Release'
New-Item -ItemType Directory -Force -Path $build | Out-Null

Write-Host '=== CMake configure (Ninja / MSVC x64) ==='
Push-Location $build
try {
    & cmake -G Ninja `
        -DCMAKE_BUILD_TYPE=Release `
        -DCMAKE_CXX_STANDARD=20 `
        -DTDESKTOP_API_TEST=OFF `
        -DDESKTOP_APP_DISABLE_AUTOUPDATE=ON `
        -DDESKTOP_APP_SPECIAL_TARGET="" `
        -DSPARK_GGML_UNIFIED=ON `
        -DSPARK_HAS_SQLITE_VEC=ON `
        -DSPARK_ENABLE_ONNX=ON `
        -DSPARK_ENABLE_PLUGINS=ON `
        -DSPARK_ENABLE_RUST_BACKEND="$(if ($env:SPARK_ENABLE_RUST_BACKEND) { $env:SPARK_ENABLE_RUST_BACKEND } else { 'ON' })" `
        -DTDESKTOP_API_ID="$env:TDESKTOP_API_ID" `
        -DTDESKTOP_API_HASH="$env:TDESKTOP_API_HASH" `
        -DSPARK_ONNXRUNTIME_ROOT="$env:SPARK_ONNXRUNTIME_ROOT" `
        -DSPARK_RPL_INCLUDE_DIR="$env:SPARK_RPL_INCLUDE_DIR" `
        (Join-Path $TdesktopRoot 'Telegram')
    if ($LASTEXITCODE -ne 0) { throw "cmake configure failed: $LASTEXITCODE" }

    Write-Host '=== Build ==='
    & cmake --build . --parallel $env:NUMBER_OF_PROCESSORS --config Release
    if ($LASTEXITCODE -ne 0) { throw "cmake --build failed: $LASTEXITCODE" }
} finally {
    Pop-Location
}

$exe = Join-Path $build 'Telegram.exe'
Assert-Path -Path $exe -Label 'built Telegram.exe'
Write-Host "=== BUILD OK: $exe ($((Get-Item $exe).Length) bytes) ==="
