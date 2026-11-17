param(
    [Parameter(Mandatory=$true)][string]$CandidateDir,
    [Parameter(Mandatory=$true)][string]$ProfileDir
)
$ErrorActionPreference = 'Stop'
$exe = Join-Path ([System.IO.Path]::GetFullPath($CandidateDir)) 'Spark.exe'
$profile = [System.IO.Path]::GetFullPath($ProfileDir)
if (-not (Test-Path -LiteralPath $exe)) { throw 'Candidate executable missing.' }
if (Test-Path -LiteralPath $profile) { throw 'GUI fixture profile must be new; existing data is never opened.' }
New-Item -ItemType Directory -Path $profile | Out-Null
$env:SPARK_PROFILE_DIR = $profile
$env:APPDATA = Join-Path $profile 'Roaming'
$env:LOCALAPPDATA = Join-Path $profile 'Local'
New-Item -ItemType Directory -Path $env:APPDATA,$env:LOCALAPPDATA | Out-Null
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class SparkGuiWindow {
 public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);
 [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int command);
 [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr wParam, IntPtr lParam);
 [DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc lpEnumFunc, IntPtr lParam);
 [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);
 [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);
 public static IntPtr FindQtMainWindow(int pid) {
  IntPtr found = IntPtr.Zero;
  EnumWindows((h, l) => {
   uint p; GetWindowThreadProcessId(h, out p);
   if ((int)p == pid && IsWindowVisible(h)) {
    var c = new StringBuilder(256); GetClassName(h, c, 256);
    if (c.ToString().Contains("QWindow")) { found = h; return false; }
   }
   return true;
  }, IntPtr.Zero);
  return found;
 }
}
'@
$process = Start-Process -FilePath $exe -WorkingDirectory (Split-Path -Parent $exe) -ArgumentList @('-many','-debug','-workdir',('"' + $profile + '"')) -PassThru
$pidOwned = $process.Id
$report = [ordered]@{ candidate=$exe; pid=$pidOwned; profile=$profile; real_login_performed=$false; account_data_copied=$false; screenshot_published=$false; token_values_disclosed=$false }
$handle = [IntPtr]::Zero
try {
    try { $idle = $process.WaitForInputIdle(20000) } catch { $idle = $false }
    $process.Refresh()
    $report.input_idle = $idle
    $report.exited_early = $process.HasExited
    if ($process.HasExited) { throw 'Candidate exited before visible GUI.' }
    $handle = [SparkGuiWindow]::FindQtMainWindow($pidOwned)
    $deadline = [datetime]::UtcNow.AddSeconds(20)
    while ($handle -eq [IntPtr]::Zero -and [datetime]::UtcNow -lt $deadline) {
        Start-Sleep -Milliseconds 200
        $process.Refresh()
        $handle = [SparkGuiWindow]::FindQtMainWindow($pidOwned)
    }
    if ($handle -eq [IntPtr]::Zero) { throw 'Candidate did not expose a main window.' }
    [SparkGuiWindow]::ShowWindow($handle,9) | Out-Null
    [SparkGuiWindow]::SetForegroundWindow($handle) | Out-Null
    $root = [System.Windows.Automation.AutomationElement]::FromHandle($handle)
    $report.window_visible = -not $root.Current.IsOffscreen
    $report.window_name = $root.Current.Name
    $safeNames = New-Object System.Collections.Generic.List[string]
    $clicked = $false
    $uiDeadline = [datetime]::UtcNow.AddSeconds(8)
    do {
        $nodes = $root.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.Condition]::TrueCondition)
        foreach ($node in $nodes) {
            try {
                $name = $node.Current.Name
                if ($name -and $name -notmatch '(?i)token=|api_hash|password|login code') { $safeNames.Add($name) }
                if (-not $clicked -and $name -match '(?i)^start messaging$|^start telegram$|^\u043d\u0430\u0447\u0430\u0442\u044c \u043e\u0431\u0449\u0435\u043d\u0438\u0435$') {
                    $pattern = $null
                    if ($node.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern,[ref]$pattern)) {
                        $pattern.Invoke()
                        $clicked = $true
                    }
                }
            } catch { }
        }
        if (-not $clicked) { Start-Sleep -Milliseconds 200 }
    } while (-not $clicked -and [datetime]::UtcNow -lt $uiDeadline)
    $report.window_name = $root.Current.Name
    $report.safe_ui_names = @($safeNames | Select-Object -Unique | Select-Object -First 40)
    $report.start_messaging_invoked = $clicked
    $deadline = [datetime]::UtcNow.AddSeconds(30)
    $tokenReplies = 0
    $apiInvalid = 0
    while ([datetime]::UtcNow -lt $deadline -and $tokenReplies -eq 0 -and $apiInvalid -eq 0) {
        Start-Sleep -Milliseconds 500
        $text = ''
        $paths = @(Join-Path $profile 'log.txt')
        $debug = Join-Path $profile 'DebugLogs'
        if (Test-Path -LiteralPath $debug) { $paths += @(Get-ChildItem -LiteralPath $debug -Filter '*.txt' -File | ForEach-Object { $_.FullName }) }
        foreach ($path in $paths) {
            if (Test-Path -LiteralPath $path) {
                try { $text += [System.IO.File]::ReadAllText($path) } catch { }
            }
        }
        $tokenReplies = [regex]::Matches($text,'auth_loginToken\b').Count
        $apiInvalid = [regex]::Matches($text,'API_ID_INVALID').Count
    }
    $report.auth_login_token_constructor_count = $tokenReplies
    $report.api_id_invalid_count = $apiInvalid
    $process.Refresh()
    $report.process_alive = -not $process.HasExited
    $report.gui_startup_verified = $report.window_visible -and $report.process_alive
    $report.api_probe_verified = $tokenReplies -gt 0 -and $apiInvalid -eq 0
} finally {
    $reportPath = Join-Path $profile 'gui-api-summary.json'
    [System.IO.File]::WriteAllText($reportPath,($report | ConvertTo-Json -Depth 5), (New-Object System.Text.UTF8Encoding($false)))
    if (-not $process.HasExited) {
        $current = Get-Process -Id $pidOwned -ErrorAction Stop
        if ($current.Path -ne $exe) { throw 'Owned process identity changed; refusing cleanup.' }
        if ($handle -ne [IntPtr]::Zero) {
            [SparkGuiWindow]::PostMessage($handle, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
        } else {
            $closed = $current.CloseMainWindow()
        }
        if (-not $current.WaitForExit(10000)) {
            $verified = Get-Process -Id $pidOwned -ErrorAction Stop
            if ($verified.Path -ne $exe) { throw 'Cleanup process identity differs from the created fixture.' }
            Stop-Process -Id $pidOwned -Force
        }
    }
    $paths = @(Join-Path $profile 'log.txt')
    $debug = Join-Path $profile 'DebugLogs'
    if (Test-Path -LiteralPath $debug) { $paths += @(Get-ChildItem -LiteralPath $debug -Filter '*.txt' -File | ForEach-Object { $_.FullName }) }
    $text = ''
    foreach ($path in $paths) {
        if (Test-Path -LiteralPath $path) {
            try { $text += [System.IO.File]::ReadAllText($path) } catch { }
        }
    }
    $report.auth_login_token_constructor_count = [regex]::Matches($text,'auth_loginToken\b').Count
    $report.api_id_invalid_count = [regex]::Matches($text,'API_ID_INVALID').Count
    $report.api_probe_verified = $report.auth_login_token_constructor_count -gt 0 -and $report.api_id_invalid_count -eq 0
    [System.IO.File]::WriteAllText($reportPath,($report | ConvertTo-Json -Depth 5), (New-Object System.Text.UTF8Encoding($false)))
}
$report | ConvertTo-Json -Depth 5
if (-not $report.gui_startup_verified -or -not $report.api_probe_verified) { exit 2 }
