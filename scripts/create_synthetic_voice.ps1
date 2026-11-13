param([Parameter(Mandatory=$true)][string]$OutputPath)
$ErrorActionPreference = 'Stop'
$absolute = [System.IO.Path]::GetFullPath($OutputPath)
if (Test-Path -LiteralPath $absolute) { throw 'Synthetic voice output must be a new file.' }
$parent = Split-Path -Parent $absolute
if (-not (Test-Path -LiteralPath $parent)) { New-Item -ItemType Directory -Path $parent | Out-Null }
Add-Type -AssemblyName System.Speech
$speaker = New-Object System.Speech.Synthesis.SpeechSynthesizer
try {
    $english = $speaker.GetInstalledVoices() | Where-Object { $_.Enabled -and $_.VoiceInfo.Culture.Name -like 'en-*' } | Select-Object -First 1
    if ($english) { $speaker.SelectVoice($english.VoiceInfo.Name) }
    $speaker.SetOutputToWaveFile($absolute)
    $speaker.Speak('This is a local Spark transcription test. The red fox walks through the winter forest.')
} finally {
    $speaker.Dispose()
}
$file = Get-Item -LiteralPath $absolute
if ($file.Length -lt 1000) { throw 'Synthetic speech WAV is unexpectedly small.' }
[pscustomobject]@{ fixture = $absolute; bytes = $file.Length; synthetic = $true; real_account_used = $false } | ConvertTo-Json
