param(
    [Parameter(Mandatory = $true)]
    [string]$CandidateDir,
    [string]$OutputDir = ".audit/spark31-visual-dump"
)

$ErrorActionPreference = "Stop"

$exePath = Join-Path (Resolve-Path $CandidateDir) "Spark.exe"
if (-not (Test-Path $exePath)) {
    throw "Spark.exe not found in $CandidateDir"
}

$absOut = [System.IO.Path]::GetFullPath($OutputDir)
if (Test-Path $absOut) {
    Remove-Item -Recurse -Force $absOut
}
New-Item -ItemType Directory -Force -Path $absOut | Out-Null

# 1. Main visual dump run on an isolated temporary SPARK_PROFILE_DIR
$profileDir = Join-Path $absOut "_profile_clean"
New-Item -ItemType Directory -Force -Path $profileDir | Out-Null

$prevProfile = $env:SPARK_PROFILE_DIR
$prevDump = $env:SPARK_VISUAL_DUMP_DIR
try {
    $env:SPARK_PROFILE_DIR = $profileDir
    $env:SPARK_VISUAL_DUMP_DIR = $absOut

    $proc = Start-Process -FilePath $exePath -ArgumentList @("--spark-visual-dump", $absOut) -WorkingDirectory (Split-Path $exePath) -PassThru
    $exited = $proc.WaitForExit(35000)
    if (-not $exited) {
        try { $proc.Kill() } catch {}
        throw "Spark visual dump timed out after 35s"
    }
    if ($proc.ExitCode -ne 0) {
        throw "Spark visual dump exited with non-zero code: $($proc.ExitCode)"
    }

    $reportPath = Join-Path $absOut "visual-report.json"
    if (-not (Test-Path $reportPath)) {
        throw "Missing visual-report.json at $reportPath"
    }
    $report = Get-Content -Raw -Path $reportPath | ConvertFrom-Json
    if (-not $report.corrupt_gif_rejected) {
        throw "Corrupt GIF was NOT rejected by WallpaperEngine::validateCandidate"
    }
    if (-not $report.sample_wallpaper_loaded) {
        throw "Sample wallpaper failed to load: $($report.sample_wallpaper_error)"
    }
    if (-not $report.modal_wallpaper_blocked) {
        throw "Modal wallpaper isolation FAILED (paintBehindWidget returned true inside GenericBox!)"
    }
    $expectedPngs = @(
        "01_theme_studio.png",
        "02_font_manager.png",
        "03_ai_model_hub.png",
        "04_surface_gallery_floating.png",
        "05_surface_gallery_docked.png",
        "06_unified_inbox_preview.png",
        "07_folder_rail_docked_and_brand.png",
        "08_oled_modal_inputs_slider.png"
    )
    foreach ($png in $expectedPngs) {
        $p = Join-Path $absOut $png
        if (-not (Test-Path $p) -or ((Get-Item $p).Length -lt 4096)) {
            throw "Missing or tiny visual capture: $p"
        }
    }

    # 2. Startup crash-sentinel rollback test (simulate previous crash mid-load)
    $sentinelProfile = Join-Path $absOut "_profile_sentinel"
    $sentinelAppDir = Join-Path $sentinelProfile "SparkDesktop"
    $sentinelOut = Join-Path $absOut "_sentinel_dump"
    New-Item -ItemType Directory -Force -Path $sentinelAppDir | Out-Null
    New-Item -ItemType Directory -Force -Path $sentinelOut | Out-Null
    $badPath = (Join-Path $absOut "_corrupt_test.gif") -replace '\\', '/'
    $iniContent = @"
[SparkDesktop]
Theme.WallpaperEnabled=true
Theme.WallpaperPath=$badPath
Theme.WallpaperLoadPending=true
Theme.WallpaperPendingPath=$badPath
"@
    $sentinelIniPath = Join-Path $sentinelAppDir "settings.ini"
    Set-Content -Path $sentinelIniPath -Value $iniContent -Encoding UTF8

    $env:SPARK_PROFILE_DIR = $sentinelProfile
    $env:SPARK_VISUAL_DUMP_DIR = $sentinelOut
    $proc2 = Start-Process -FilePath $exePath -ArgumentList @("--spark-visual-dump", $sentinelOut) -WorkingDirectory (Split-Path $exePath) -PassThru
    $exited2 = $proc2.WaitForExit(35000)
    if (-not $exited2) {
        try { $proc2.Kill() } catch {}
        throw "Sentinel rollback run timed out after 35s"
    }
    if ($proc2.ExitCode -ne 0) {
        throw "Sentinel rollback run exited with code $($proc2.ExitCode)"
    }
    $updatedIni = Get-Content -Raw -Path $sentinelIniPath
    if ($updatedIni -notmatch "Theme\.WallpaperLoadPending=false") {
        throw "Startup crash-sentinel did NOT clear Theme.WallpaperLoadPending=false!"
    }
    if ($updatedIni -notmatch "Theme\.WallpaperQuarantine=.*_corrupt_test\.gif") {
        throw "Quarantined path (_corrupt_test.gif) was NOT persisted in settings.ini!"
    }

    Write-Host "VISUAL_DUMP_PASS: 8 PNGs verified, modal wallpaper isolation PASS, corrupt GIF rejected, crash-sentinel rollback & quarantine PASS."
} finally {
    $env:SPARK_PROFILE_DIR = $prevProfile
    $env:SPARK_VISUAL_DUMP_DIR = $prevDump
}
