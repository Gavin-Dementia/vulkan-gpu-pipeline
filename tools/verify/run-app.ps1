<#
.SYNOPSIS
  Launches the renderer, drives it with a scripted list of steps (resize,
  clicks, key holds, ImGui clicks), takes window screenshots, closes it
  cleanly and reports validation-layer lines from its stdout.

.DESCRIPTION
  This repo has no automated test suite (see docs/guides/dev-workflow.md); verification is
  "does it build, and does the running app look right". This script makes
  that repeatable. Typical uses:
    - 0 validation errors in RT and RENDERER_DISABLE_RT=1 modes
    - screenshots before/after a change, compared with diff-shots.py
    - driving ImGui toggles (Shift reveals the cursor, see Camera.cpp)

  Exit code: 0 = app exited and no validation lines; 1 = validation lines
  found; 2 = app failed to start / crashed; 3 = aborted because the app
  window could not be brought to the foreground (someone is using the
  machine - Windows refuses focus changes then). In that case no input is
  sent and no screenshot is taken, so nothing lands in other windows.

.PARAMETER Steps
  ';'-separated list, executed in order after startup. Coordinates are
  window-relative pixels (same space as the screenshots this script takes).
    wait:MS          sleep
    shot:NAME        screenshot -> <OutDir>\<NAME>.png
    size:W,H         move/resize the window to (50,50) W x H
    click:X,Y        left click (mouse-look mode: fires the projectile)
    uiclick:X,Y      left click with Shift held (cursor mode: ImGui gets it)
    key:VK,MS        hold a virtual key for MS ms (e.g. 0x53 = S, back off)
    fire             click at the viewport's centre-left (projectile)

.EXAMPLE
  # default frame + no-RT frame, both checked for validation errors
  .\tools\verify\run-app.ps1 -OutDir $env:TEMP\v -Steps "shot:rt"
  .\tools\verify\run-app.ps1 -OutDir $env:TEMP\v -DisableRt -Steps "shot:nort"

.EXAMPLE
  # deterministic A/B (spin paused from the first frame)
  .\tools\verify\run-app.ps1 -OutDir $env:TEMP\a -StartPaused -Steps "shot:frame"
  # ... rebuild with the change ...
  .\tools\verify\run-app.ps1 -OutDir $env:TEMP\b -StartPaused -Steps "shot:frame"
  python tools\verify\diff-shots.py $env:TEMP\a\frame.png $env:TEMP\b\frame.png --viewport

.EXAMPLE
  # Lighting tab -> Shadows combo -> "Ray traced", at the default 1296x759 window
  .\tools\verify\run-app.ps1 -OutDir $env:TEMP\v -Steps "uiclick:1098,41;uiclick:1050,159;uiclick:1050,201;wait:500;shot:rtshadows"
#>
param(
    [Parameter(Mandatory = $true)][string]$OutDir,
    [string]$Steps = "shot:frame",
    [int]$StartupSeconds = 4,
    [switch]$DisableRt,
    [switch]$StartPaused,
    [string]$Exe = ""
)

$ErrorActionPreference = "Stop"
$repo = Resolve-Path (Join-Path $PSScriptRoot "..\..")
if ($Exe -eq "") { $Exe = Join-Path $repo "build\bin\Debug\app.exe" }
$workDir = Join-Path $repo "build\bin"   # assets/shaders live here, not in Debug\ (docs/guides/setup.md)
if (-not (Test-Path $Exe)) { Write-Error "app not found: $Exe (build first)"; exit 2 }
New-Item -ItemType Directory -Force $OutDir | Out-Null

Add-Type -AssemblyName System.Drawing
if (-not ("VerifyW32" -as [type])) {
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class VerifyW32 {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr h, int x, int y, int w, int hh, bool repaint);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint f, UIntPtr e);
}
"@
}
[VerifyW32]::SetProcessDPIAware() | Out-Null   # screenshots in physical pixels

$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = $Exe
$psi.WorkingDirectory = $workDir
$psi.UseShellExecute = $false
$psi.RedirectStandardOutput = $true
$psi.RedirectStandardError = $true
if ($DisableRt) { $psi.EnvironmentVariables["RENDERER_DISABLE_RT"] = "1" } else { $psi.EnvironmentVariables.Remove("RENDERER_DISABLE_RT") }
if ($StartPaused) { $psi.EnvironmentVariables["RENDERER_START_PAUSED"] = "1" } else { $psi.EnvironmentVariables.Remove("RENDERER_START_PAUSED") }

$p = [System.Diagnostics.Process]::Start($psi)
# Read both pipes asynchronously: stdout is fully buffered when redirected
# (docs/guides/dev-workflow.md section 5), so it only arrives at exit - a clean close flushes it.
$outTask = $p.StandardOutput.ReadToEndAsync()
$errTask = $p.StandardError.ReadToEndAsync()

$deadline = (Get-Date).AddSeconds(30)
while ($p.MainWindowHandle -eq [IntPtr]::Zero -and (Get-Date) -lt $deadline -and -not $p.HasExited) {
    Start-Sleep -Milliseconds 200; $p.Refresh()
}
if ($p.HasExited -or $p.MainWindowHandle -eq [IntPtr]::Zero) {
    Write-Output "app did not open a window"
    if (-not $p.HasExited) { $p.Kill() }
    exit 2
}
Start-Sleep -Seconds $StartupSeconds
$h = $p.MainWindowHandle

function Get-WinRect {
    $r = New-Object VerifyW32+RECT
    [VerifyW32]::GetWindowRect($h, [ref]$r) | Out-Null
    return $r
}
function Invoke-Click([int]$x, [int]$y) {
    $r = Get-WinRect
    [VerifyW32]::SetCursorPos($r.L + $x, $r.T + $y) | Out-Null
    Start-Sleep -Milliseconds 150
    [VerifyW32]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 80
    [VerifyW32]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 400
}
function Save-Shot([string]$name) {
    $r = Get-WinRect
    $bmp = New-Object System.Drawing.Bitmap ($r.R - $r.L), ($r.B - $r.T)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.L, $r.T, 0, 0, $bmp.Size)
    $path = Join-Path $OutDir "$name.png"
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
    Write-Output "shot: $path"
}

# Refocus before every step and VERIFY it worked: if another window is in
# front, clicks would land in it and CopyFromScreen would capture it (it
# grabs the screen, not the window). Windows silently refuses focus changes
# while the user is actively using another app, so this can fail.
function Confirm-Foreground {
    for ($i = 0; $i -lt 10; $i++) {
        [VerifyW32]::SetForegroundWindow($h) | Out-Null
        Start-Sleep -Milliseconds 100
        if ([VerifyW32]::GetForegroundWindow() -eq $h) { return $true }
    }
    return $false
}

$VK_LSHIFT = 0xA0
$aborted = $false
foreach ($step in ($Steps -split ';' | Where-Object { $_ -ne "" })) {
    if ($p.HasExited) { break }
    if (-not (Confirm-Foreground)) {
        Write-Output "ABORT: app window is not in the foreground (machine in use?) - no input sent, no screenshot taken. Step: $step"
        $aborted = $true
        break
    }
    $op, $arg = $step -split ':', 2
    switch ($op) {
        "wait"    { Start-Sleep -Milliseconds ([int]$arg) }
        "shot"    { Save-Shot $arg }
        "size"    { $wh = $arg -split ','; [VerifyW32]::MoveWindow($h, 50, 50, [int]$wh[0], [int]$wh[1], $true) | Out-Null; Start-Sleep -Milliseconds 1200 }
        "click"   { $xy = $arg -split ','; Invoke-Click ([int]$xy[0]) ([int]$xy[1]) }
        "uiclick" { $xy = $arg -split ','
                    [VerifyW32]::keybd_event($VK_LSHIFT, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 300
                    Invoke-Click ([int]$xy[0]) ([int]$xy[1])
                    [VerifyW32]::keybd_event($VK_LSHIFT, 0, 2, [UIntPtr]::Zero); Start-Sleep -Milliseconds 200 }
        "key"     { $km = $arg -split ','
                    [VerifyW32]::keybd_event([byte][Convert]::ToInt32($km[0], 16), 0, 0, [UIntPtr]::Zero)
                    Start-Sleep -Milliseconds ([int]$km[1])
                    [VerifyW32]::keybd_event([byte][Convert]::ToInt32($km[0], 16), 0, 2, [UIntPtr]::Zero)
                    Start-Sleep -Milliseconds 300 }
        "fire"    { $r = Get-WinRect; Invoke-Click ([int](($r.R - $r.L) * 0.35)) ([int](($r.B - $r.T) / 2)) }
        default   { Write-Output "unknown step: $step" }
    }
}

$crashed = $p.HasExited
if (-not $p.HasExited) {
    $p.CloseMainWindow() | Out-Null
    if (-not $p.WaitForExit(15000)) { $p.Kill(); $crashed = $true }
}
$p.WaitForExit()

$log = Join-Path $OutDir "run.log"
($outTask.Result + "`n--- stderr ---`n" + $errTask.Result) | Out-File -Encoding utf8 $log
$validation = @(Get-Content $log | Select-String -Pattern "Validation Error|Validation Warning|VUID-")
Write-Output ("log: $log  exit=" + $p.ExitCode + "  validation lines: " + $validation.Count)
$validation | Select-Object -First 10 | ForEach-Object { Write-Output ("  " + $_.Line) }

if ($crashed -or $p.ExitCode -ne 0) { exit 2 }
if ($aborted) { exit 3 }
if ($validation.Count -gt 0) { exit 1 }
exit 0
