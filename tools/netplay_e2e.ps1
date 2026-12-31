# CLI end-to-end automation for ViiSports Resort 2P netplay (Table Tennis).
#
# Quest mode (default): Quest = Host / Player 1 (VR, driven through debug.wiicompiled.* props), this PC = Client /
#   Player 2 (desktop, no VR, driven through a synthetic-input file: RESORT_SYNTH_INPUT, no window focus needed).
# PC mode: both peers on this PC (host + client windows) with synthetic-input files - validates the harness, the
#   menus, the 2P start prompt and the flow telemetry without a headset; VR serving is Quest-only.
#
# Examples:
#   powershell -File tools\netplay_e2e.ps1 -Mode quest -Stage full            # run the whole scenario
#   powershell -File tools\netplay_e2e.ps1 -Mode quest -Stage full -Build     # sync runtime, build desktop + APK, install
#   powershell -File tools\netplay_e2e.ps1 -Mode pc -Stage probe              # harness smoke test, no headset needed
#   powershell -File tools\netplay_e2e.ps1 -Mode quest -Stage menus           # stop at Table Tennis scene 11
#
# Stages: connect | menus | match | serve | full | probe
# Run output: <workspace>/test/e2e_<timestamp>/{e2e.log,report.json,*.png,logs/}
[CmdletBinding()]
param(
    [ValidateSet('quest', 'pc')][string]$Mode = 'quest',
    [ValidateSet('connect', 'menus', 'match', 'serve', 'full', 'probe')][string]$Stage = 'full',
    [switch]$Build,
    [switch]$KeepRunning,
    [string]$QuestIp = '192.168.100.18',
    [string]$AdbPath = '',
    [int]$PortHost = 27900,
    [int]$PortClient = 27901,
    [int]$TargetPoints = 6,
    [int]$TimeoutSeconds = 420,
    [int]$MaxServeRounds = 60,
    [int]$InputDelay = 2,
    [int]$DesyncInterval = 300,
    [string]$OutDir = '',
    [string]$NandSeedDir = ''
)

$ErrorActionPreference = 'Stop'
$script:Repo = Split-Path -Parent $PSScriptRoot
$script:Workspace = Split-Path -Parent $script:Repo
$script:Kit = Join-Path $script:Workspace 'ViiSportsBuilder\kit'
$script:GameDir = Join-Path $script:Workspace 'ViiSportsBuilder\ViiSportsResort'
$script:Exe = Join-Path $script:GameDir 'ViiSportsResort.exe'
if (-not $OutDir) { $OutDir = Join-Path $script:Workspace ("test\e2e_" + (Get-Date -Format 'yyyyMMdd_HHmmss')) }
$script:OutDir = $OutDir
New-Item -ItemType Directory -Force $script:OutDir, (Join-Path $script:OutDir 'logs') | Out-Null
$script:LogFile = Join-Path $script:OutDir 'e2e.log'
$script:Checks = New-Object System.Collections.Generic.List[object]
$script:Seq = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds() * 100
$script:P1FirstServeDone = $false  # first serve of the match is tossed from the intro stance (see Invoke-P1ServeQuest)
$script:P2FirstServeDone = $false  # same for P2 (see Invoke-DesktopServe)
$script:PcProc = $null
$script:PcHostProc = $null
$script:HostLog = ''
$script:ClientLog = ''
$script:QuestLog = ''
$script:QuestLogDir = ''
$script:RemoteRoot = '/sdcard/Android/data/org.viisports.quest/files/ViiSportsResort'
if (-not $AdbPath) { $AdbPath = Join-Path $env:LOCALAPPDATA 'Android\Sdk\platform-tools\adb.exe' }
$script:Adb = $AdbPath
$script:SynthP1 = Join-Path $script:OutDir 'synth_p1.txt'
$script:SynthP2 = Join-Path $script:OutDir 'synth_p2.txt'
$script:P1S = @{ hold = ''; mouse = '0,0'; stick = '0,0'; swing = '0,0'; shake = 0 }
$script:P2S = @{ hold = ''; mouse = '0.5,0'; stick = '0,0'; swing = '0,0'; shake = 0 }
$script:Report = [ordered]@{}
$script:Hiders = @{}
$script:CaptureLog = New-Object System.Collections.Generic.List[object]
$script:Deadline = $null

# ----------------------------------------------------------------------------------------------- logging / checks
function Write-Log {
    param([string]$Message, [string]$Level = 'INFO')
    $line = ('{0:HH:mm:ss.fff} [{1}] {2}' -f (Get-Date), $Level, $Message)
    Write-Host $line
    for ($try = 0; $try -lt 5; $try++) {
        try {
            Add-Content -Path $script:LogFile -Value $line -Encoding utf8 -ErrorAction Stop
            break
        } catch {
            Start-Sleep -Milliseconds 30
        }
    }
}
function Add-Check {
    param([string]$Name, [bool]$Pass, [string]$Detail = '')
    $script:Checks.Add([PSCustomObject]@{ Name = $Name; Pass = $Pass; Detail = $Detail })
    $lvl = if ($Pass) { 'INFO' } else { 'ERROR' }
    Write-Log ("CHECK {0}: {1}{2}" -f $(if ($Pass) { 'PASS' } else { 'FAIL' }), $Name, $(if ($Detail) { " ($Detail)" } else { '' })) $lvl
}
function Next-Seq { $script:Seq++; return $script:Seq }
function Get-RemainingSec {
    # Seconds left in the scenario budget (-TimeoutSeconds, set after builds in Invoke-E2E).
    # Before the deadline is armed this returns the full budget so early waits stay unclamped.
    if (-not $script:Deadline) { return $TimeoutSeconds }
    return [Math]::Max(0, [int]($script:Deadline - (Get-Date)).TotalSeconds)
}

# ----------------------------------------------------------------------------------------------- synthetic PC input
function Format-Synth {
    param($State)
    $parts = @("mouse=$($State.mouse)")
    if ($State.hold) { $parts += "hold=$($State.hold)" }
    if ($State.stick -and $State.stick -ne '0,0') { $parts += "stick=$($State.stick)" }
    if ($State.swing -and $State.swing -ne '0,0') { $parts += "swing=$($State.swing)" }
    if ($State.shake) { $parts += 'shake=1' }
    return ($parts -join ' ')
}
function Write-Synth {
    param([string]$Path, [string]$Spec, [switch]$Quiet)
    $text = if ($Spec) { $Spec + "`n" } else { '' }
    $ok = $false
    $enc = New-Object System.Text.UTF8Encoding -ArgumentList $false
    for ($i = 0; $i -lt 25 -and -not $ok; $i++) {
        try {
            $tmp = "$Path.$([System.Diagnostics.Process]::GetCurrentProcess().Id).tmp"
            [System.IO.File]::WriteAllText($tmp, $text, $enc)
            if (Test-Path -LiteralPath $Path) { [System.IO.File]::Delete($Path) }
            [System.IO.File]::Move($tmp, $Path)
            $ok = $true
        } catch {
            Start-Sleep -Milliseconds 15
        }
    }
    if (-not $ok) { Write-Log "synth write failed: $Path" 'WARN' }
    if (-not $Quiet) { Write-Log "synth $(Split-Path -Leaf $Path): $Spec" }
}
function Sync-Synth {
    param([int]$Player)
    if ($Player -eq 1) { Write-Synth $script:SynthP1 (Format-Synth $script:P1S) -Quiet }
    else { Write-Synth $script:SynthP2 (Format-Synth $script:P2S) -Quiet }
}
function Initialize-SynthFiles {
    Write-Synth $script:SynthP1 (Format-Synth $script:P1S)
    Write-Synth $script:SynthP2 (Format-Synth $script:P2S)
}

# ----------------------------------------------------------------------------------------------- adb / Quest
function Invoke-Adb {
    param([string[]]$AdbArgs)
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        return (& $script:Adb @AdbArgs 2>$null)
    } finally {
        $ErrorActionPreference = $prev
    }
}
function Adb-Sh {
    param([string]$Command)
    $out = Invoke-Adb @('shell', $Command)
    if ($null -eq $out) { return '' }
    return (($out -join "`n") -replace "`r", '').Trim()
}
function Get-AdbDevices {
    $lines = Invoke-Adb @('devices') | Select-Object -Skip 1
    return @($lines | Where-Object { $_ -match '\tdevice$' } | ForEach-Object { ($_ -split "`t")[0] })
}
function Get-QuestWindowState {
    $power = Adb-Sh "dumpsys power | grep -E 'mWakefulness='"
    $windows = Adb-Sh "dumpsys window windows | grep -E 'Window #|SensorLockActivity|GuardianDialogActivity'"
    $proc = Adb-Sh "ps -A | grep -i viisports"
    [PSCustomObject]@{
        Wake         = ($power -match 'mWakefulness=Awake')
        SensorLocked = ($windows -match 'SensorLockActivity')
        Guardian     = ($windows -match 'GuardianDialogActivity')
        Running      = ($proc.Length -gt 0)
    }
}
function Connect-Quest {
    [void](Invoke-Adb @('start-server'))
    $devs = Get-AdbDevices
    if (-not $devs) {
        Write-Log "No adb device; trying Wi-Fi connect ${QuestIp}:5555" 'WARN'
        [void](Invoke-Adb @('connect', "${QuestIp}:5555"))
        Start-Sleep -Seconds 2
        $devs = Get-AdbDevices
    }
    if (-not $devs) { throw "No Quest over adb (USB or ${QuestIp}:5555). Connect the headset by USB or Wi-Fi debugging." }
    Write-Log "adb device: $($devs -join ', ')"
    [void](Adb-Sh 'input keyevent KEYCODE_WAKEUP; am broadcast -a com.oculus.vrpowermanager.prox_close')
    Start-Sleep -Seconds 2
    $st = Get-QuestWindowState
    for ($i = 0; $i -lt 6 -and ($st.SensorLocked -or $st.Guardian -or -not $st.Wake); $i++) {
        [void](Adb-Sh 'input keyevent KEYCODE_WAKEUP; am broadcast -a com.oculus.vrpowermanager.prox_close')
        Start-Sleep -Seconds 2
        $st = Get-QuestWindowState
    }
    if ($st.SensorLocked) { throw 'Quest SensorLockActivity is showing: press the physical power button or wear the headset once, then re-run.' }
    if ($st.Guardian) { throw 'Quest GuardianDialogActivity is showing: confirm the Guardian in the headset once, then re-run.' }
    if (-not $st.Wake) { throw 'Quest did not wake up over adb.' }
    Write-Log "Quest ready: Wake=$($st.Wake) SensorLocked=$($st.SensorLocked) Guardian=$($st.Guardian) Running=$($st.Running)"
    Add-Check 'Quest reachable and unlocked over adb' $true ''
}
function Q-SetProp {
    param([string]$Name, [string]$Value)
    [void](Adb-Sh "setprop $Name $Value")
}
function Q-Inject {
    param([string]$Buttons)
    $s = Next-Seq
    Q-SetProp 'debug.wiicompiled.inject' "${s}:$Buttons"
    Write-Log "Quest inject $Buttons (seq $s)"
}
function Q-Pointer {
    param([string]$X, [string]$Y)
    $s = Next-Seq
    Q-SetProp 'debug.wiicompiled.pointer' "${s}:$X,$Y"
    Write-Log "Quest pointer ($X,$Y)"
}
function Q-PointerOff { Q-SetProp 'debug.wiicompiled.pointer' 'off' }
function Q-Pose {
    param([string]$Spec)
    $s = Next-Seq
    Q-SetProp 'debug.wiicompiled.pose6dof' "${s}:$Spec"
}
function Q-PoseOff { Q-SetProp 'debug.wiicompiled.pose6dof' 'off' }
function Q-LogCount {
    param([string]$Literal)
    if (-not $script:QuestLog) { return 0 }
    $n = Adb-Sh "grep -a -c -F '$Literal' '$($script:QuestLog)'"
    $v = 0; [void][int]::TryParse($n, [ref]$v); return $v
}
function Q-LogLines {
    param([string]$Literal, [int]$TailBytes = 500000, [int]$Last = 6)
    if (-not $script:QuestLog) { return @() }
    $out = Adb-Sh "tail -c $TailBytes '$($script:QuestLog)' | tr -d '\000' | grep -a -F '$Literal' | tail -n $Last"
    if (-not $out) { return @() }
    return @($out -split "`n")
}
function Q-Capture {
    param([string]$Name)
    $local = Join-Path $script:OutDir "$Name.png"
    [void](Adb-Sh 'screencap -p /data/local/tmp/e2e_cap.png')
    [void](Invoke-Adb @('pull', '/data/local/tmp/e2e_cap.png', $local))
    [void](Adb-Sh 'rm -f /data/local/tmp/e2e_cap.png')
    if (Test-Path $local) { Write-Log "quest capture $local ($((Get-Item $local).Length) bytes)"; return $local }
    Write-Log "quest capture failed for $Name" 'WARN'
    return ''
}
function Q-GetState {
    $txt = Adb-Sh "cat $($script:RemoteRoot)/png_state.txt 2>/dev/null"
    return (ConvertFrom-FlowText $txt)
}
function ConvertFrom-FlowText {
    param([string]$txt)
    if (-not $txt -or $txt -notmatch 'seq=') { return $null }
    $h = @{}
    foreach ($kv in ($txt -split '\s+')) { if ($kv -match '^([^=]+)=(.*)$') { $h[$Matches[1]] = $Matches[2] } }
    return $h
}
function Q-InstallConfig {
    $cfg = Join-Path $script:Repo 'tools\quest_config.toml'
    if (-not (Test-Path $cfg)) { throw "Missing $cfg" }
    [void](Adb-Sh "if [ -f $($script:RemoteRoot)/Config.toml ] && [ ! -f $($script:RemoteRoot)/Config.toml.e2e.bak ]; then cp $($script:RemoteRoot)/Config.toml $($script:RemoteRoot)/Config.toml.e2e.bak; fi")
    [void](Invoke-Adb @('push', $cfg, "$($script:RemoteRoot)/Config.toml"))
    [void](Adb-Sh "chmod 666 $($script:RemoteRoot)/Config.toml")
    Write-Log "Quest Config.toml pushed from $cfg"
}
function Q-RestoreConfig {
    [void](Adb-Sh "if [ -f $($script:RemoteRoot)/Config.toml.e2e.bak ]; then cp $($script:RemoteRoot)/Config.toml.e2e.bak $($script:RemoteRoot)/Config.toml && rm -f $($script:RemoteRoot)/Config.toml.e2e.bak && echo restored; else echo nobak; fi")
}

# ----------------------------------------------------------------------------------------------- PC helpers
if (-not ('E2E.Cap' -as [type])) {
    Add-Type -AssemblyName System.Drawing
    Add-Type -TypeDefinition @"
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;
namespace E2E {
public static class Cap {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hWnd, IntPtr hdc, uint flags);
    [DllImport("user32.dll", EntryPoint="GetWindowLongPtrW")] public static extern IntPtr GetWindowLongPtrW(IntPtr h, int n);
    [DllImport("user32.dll", EntryPoint="SetWindowLongPtrW")] public static extern IntPtr SetWindowLongPtrW(IntPtr h, int n, IntPtr v);
    [DllImport("user32.dll")] public static extern bool SetLayeredWindowAttributes(IntPtr h, uint crKey, byte bAlpha, uint flags);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll", EntryPoint="GetWindowTextW", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, System.Text.StringBuilder s, int n);
    // Undo the hide on a background thread (used only for -KeepRunning): opaque again, back in taskbar/Alt-Tab.
    public static Thread UnhideThread(IntPtr h) {
        var t = new Thread(delegate() {
            try {
                SetLayeredWindowAttributes(h, 0, 255, 2);
                long ex = GetWindowLongPtrW(h, -20).ToInt64();
                SetWindowLongPtrW(h, -20, new IntPtr(ex & ~0x80L & ~0x80000L & ~0x08000000L));
                ShowWindowAsync(h, 5); // SW_SHOW
            } catch { }
        });
        t.IsBackground = true; t.Start(); return t;
    }
}
// Applies the invisible-window treatment from a sacrificial background thread.
// The game thread does not pump messages during startup/handshake, so synchronous style calls
// (SetWindowLongPtrW) block until the first pump (guest loop after handshake). Doing them here
// keeps the harness thread deadlock-free; the queued SW_HIDE posts land at that same first pump.
// Never call SetForegroundWindow / SendInput anywhere in this harness.
public sealed class Hider {
    private readonly IntPtr _h; private volatile bool _stop; private readonly Thread _t;
    public string Result = "pending"; public long HideMs = -1; public long StyledMs = -1;
    public Hider(IntPtr h) { _h = h; _t = new Thread(Loop); _t.IsBackground = true; _t.Name = "E2E-Hider"; }
    public void Start() { _t.Start(); }
    public void Stop() { _stop = true; }
    private void Loop() {
        var sw = Stopwatch.StartNew();
        try {
            Cap.ShowWindowAsync(_h, 0); // SW_HIDE (posted; processed when the target first pumps)
            while (!_stop && sw.ElapsedMilliseconds < 30000) {
                if (!Cap.IsWindowVisible(_h)) { HideMs = sw.ElapsedMilliseconds; break; }
                Cap.ShowWindowAsync(_h, 0); Thread.Sleep(50);
            }
            for (int k = 0; k < 3 && !_stop; k++) {
                IntPtr ex = Cap.GetWindowLongPtrW(_h, -20);
                IntPtr want = new IntPtr(ex.ToInt64() | 0x80 | 0x08000000 | 0x80000); // TOOLWINDOW | NOACTIVATE | LAYERED
                Cap.SetWindowLongPtrW(_h, -20, want); // may block on THIS thread until target pumps - ok
                Cap.SetLayeredWindowAttributes(_h, 0, 1, 2); // alpha=1: invisible but still presenting
                Cap.SetWindowPos(_h, (IntPtr)1, 0, 0, 0, 0, 0x4000 | 0x1 | 0x2 | 0x10); // HWND_BOTTOM, ASYNC, NOACTIVATE
                long now = Cap.GetWindowLongPtrW(_h, -20).ToInt64();
                if ((now & 0x80000) != 0 && (now & 0x08000000) != 0) { StyledMs = sw.ElapsedMilliseconds; break; }
                Thread.Sleep(100);
            }
            Cap.ShowWindowAsync(_h, 4); // SW_SHOWNOACTIVATE: visible to DWM/app, never takes focus
            Thread.Sleep(80);
            if (Cap.GetForegroundWindow() == _h) { Cap.ShowWindowAsync(_h, 0); Thread.Sleep(60); Cap.ShowWindowAsync(_h, 4); }
            Result = "done hideMs=" + HideMs + " styledMs=" + StyledMs;
        } catch (Exception e) { Result = "err " + e.Message; }
    }
}
}
"@
}
function Get-ForegroundText {
    # Diagnostic read-only (never SetForegroundWindow): which window currently holds focus.
    $h = [E2E.Cap]::GetForegroundWindow()
    if ($h -eq [IntPtr]::Zero) { return '' }
    $sb = New-Object System.Text.StringBuilder 256
    [void][E2E.Cap]::GetWindowTextW($h, $sb, 256)
    return $sb.ToString()
}
function Assert-PcWindowHidden {
    # Re-apply the invisible treatment synchronously. ONLY call when the target is known to pump
    # messages (post-title captures): SetWindowLongPtrW sends synchronously and would block for
    # minutes against the non-pumping startup/handshake thread (verified 2026-12-30).
    param([System.Diagnostics.Process]$Process, [string]$Tag)
    if (-not $Process) { return $false }
    $Process.Refresh(); $h = $Process.MainWindowHandle
    if ($h -eq [IntPtr]::Zero) { return $false }
    $ex = [E2E.Cap]::GetWindowLongPtrW($h, -20).ToInt64()
    $need = $ex -bor 0x80 -bor 0x08000000 -bor 0x80000
    if ($ex -ne $need) { [void][E2E.Cap]::SetWindowLongPtrW($h, -20, [IntPtr]$need) }
    [void][E2E.Cap]::SetLayeredWindowAttributes($h, 0, 1, 2)
    [void][E2E.Cap]::SetWindowPos($h, [IntPtr]1, 0, 0, 0, 0, 0x4000 -bor 0x1 -bor 0x2 -bor 0x10)
    $ex2 = [E2E.Cap]::GetWindowLongPtrW($h, -20).ToInt64()
    $ok = (($ex2 -band 0x80000) -ne 0) -and (($ex2 -band 0x08000000) -ne 0) -and (($ex2 -band 0x80) -ne 0)
    if (-not $ok) { Write-Log "window styles not fully applied ($Tag) ex=0x$($ex2.ToString('X'))" 'WARN' }
    return $ok
}
function Get-CaptureStats {
    param([string]$Path)
    $bmp = [System.Drawing.Bitmap]::FromFile($Path)
    $stepX = [Math]::Max(1, [int]($bmp.Width / 120)); $stepY = [Math]::Max(1, [int]($bmp.Height / 120))
    $black = 0; $tot = 0; $sum = 0.0; $sum2 = 0.0
    for ($y = 0; $y -lt $bmp.Height; $y += $stepY) {
        for ($x = 0; $x -lt $bmp.Width; $x += $stepX) {
            $c = $bmp.GetPixel($x, $y); $lum = ($c.R + $c.G + $c.B) / 3.0
            if (($c.R + $c.G + $c.B) -lt 30) { $black++ }
            $sum += $lum; $sum2 += $lum * $lum; $tot++
        }
    }
    $bmp.Dispose()
    $mean = $sum / [Math]::Max(1, $tot)
    $sd = [Math]::Sqrt([Math]::Max(0, $sum2 / [Math]::Max(1, $tot) - $mean * $mean))
    return @{ BlackFrac = [Math]::Round($black / [Math]::Max(1, $tot), 4); LumMean = [Math]::Round($mean, 1); LumStd = [Math]::Round($sd, 1) }
}
function Capture-PcWindow {
    param([System.Diagnostics.Process]$Process, [string]$Name)
    if (-not $Process) { return '' }
    $Process.Refresh()
    $h = $Process.MainWindowHandle
    if ($h -eq [IntPtr]::Zero) { Write-Log "pc capture skipped ($Name): no window" 'WARN'; return '' }
    $local = Join-Path $script:OutDir "$Name.png"
    $stats = $null; $ok = $false; $w = 0; $hh = 0
    for ($attempt = 1; $attempt -le 2; $attempt++) {
        try { [void](Assert-PcWindowHidden $Process $Name) } catch { Write-Log "assert-hidden failed ($Name): $($_.Exception.Message)" 'WARN' }
        $r = New-Object E2E.Cap+RECT
        [void][E2E.Cap]::GetWindowRect($h, [ref]$r)
        $w = [Math]::Max(1, $r.Right - $r.Left); $hh = [Math]::Max(1, $r.Bottom - $r.Top)
        $bmp = New-Object System.Drawing.Bitmap $w, $hh
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $hdc = $g.GetHdc()
        $ok = [E2E.Cap]::PrintWindow($h, $hdc, 2)  # PW_RENDERFULLCONTENT: full surface even occluded/layered
        $g.ReleaseHdc($hdc); $g.Dispose()
        $bmp.Save($local, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
        $stats = Get-CaptureStats $local
        if ($ok -and $stats.BlackFrac -lt 0.98) { break }
        Write-Log "pc capture $Name attempt $attempt suspect (ok=$ok blackFrac=$($stats.BlackFrac) mean=$($stats.LumMean))" 'WARN'
        Start-Sleep -Milliseconds 400
    }
    $bytes = (Get-Item $local).Length
    $script:CaptureLog.Add([PSCustomObject]@{ Name = $Name; Path = $local; Bytes = $bytes; PrintOk = [bool]$ok; BlackFrac = $stats.BlackFrac; LumMean = $stats.LumMean; LumStd = $stats.LumStd })
    Write-Log "pc capture $local (${w}x${hh} ok=$ok bytes=$bytes blackFrac=$($stats.BlackFrac) lumMean=$($stats.LumMean) lumStd=$($stats.LumStd))"
    if (-not $ok -or $stats.BlackFrac -ge 0.98) {
        Add-Check "capture $Name non-black" $false "ok=$ok blackFrac=$($stats.BlackFrac) bytes=$bytes"
    }
    return $local
}
function Pc-FindLog {
    param([string]$UserDataDir)
    $root = Join-Path $UserDataDir 'Logs'
    if (-not (Test-Path $root)) { return '' }
    $d = Get-ChildItem $root -Directory | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $d) { return '' }
    return (Join-Path $d.FullName 'console.log')
}
function Pc-LogCount {
    param([string]$LogPath, [string]$Literal)
    if (-not $LogPath -or -not (Test-Path $LogPath)) { return 0 }
    return @(Select-String -Path $LogPath -SimpleMatch $Literal -ErrorAction SilentlyContinue).Count
}
function Pc-GetState {
    param([string]$UserDataDir)
    $p = Join-Path $UserDataDir 'png_state.txt'
    if (-not (Test-Path $p)) { return $null }
    return (ConvertFrom-FlowText (Get-Content -Path $p -Raw -ErrorAction SilentlyContinue))
}
function Stop-StrayGameProcesses {
    param([string]$Reason = '')
    # Orphans from a previously hard-killed run would hold the netplay ports and lock the exe
    # (breaking -Build's Copy-Item). Only our own exe path is touched.
    $strays = @(Get-Process -Name 'ViiSportsResort' -ErrorAction SilentlyContinue | Where-Object { try { $_.Path -eq $script:Exe } catch { $false } })
    foreach ($sp in $strays) {
        Write-Log "killing stray game pid=$($sp.Id) ($Reason)" 'WARN'
        try { Stop-Process -Id $sp.Id -Force -ErrorAction SilentlyContinue } catch {}
    }
    if ($strays.Count -gt 0) { Start-Sleep -Milliseconds 600 }
}
function Start-PcPeer {
    param([ValidateSet('host', 'client')][string]$Role, [string]$TargetIp, [string]$UserData, [string]$SynthPath, [string]$SeedNand = '')
    New-Item -ItemType Directory -Force $UserData | Out-Null
    if ($SeedNand -and (Test-Path $SeedNand) -and -not (Test-Path (Join-Path $UserData 'NAND'))) {
        Copy-Item -Path $SeedNand -Destination (Join-Path $UserData 'NAND') -Recurse -Force
        Write-Log "seeded NAND from $SeedNand"
    }
    $a = @('--no-vr', '--player-index', $(if ($Role -eq 'host') { '0' } else { '1' }), '--players', '2',
        '--input-delay', "$InputDelay", '--desync-interval', "$DesyncInterval", '--no-lobby', '--user-data', $UserData)
    if ($Role -eq 'host') {
        $a = @('--netplay-host', '--netplay-port', "$PortHost", '--netplay-peer-port', "$PortClient") + $a
    } else {
        $a = @('--netplay-client', $TargetIp, '--netplay-port', "$PortClient", '--netplay-peer-port', "$PortHost") + $a
    }
    $env:RESORT_SYNTH_INPUT = $SynthPath
    $env:RESORT_WIIMOTE_LOG = '1'
    $env:WII_PNGFLOW = '1'
    $env:RESORT_HEADLESS = '1'
    # Harness paddle for netplay P2 (see Invoke-DesktopServe / ReadDebugPaddleSpec in wsr_vr_table_tennis.cpp)
    $env:WSR_PNGPADDLE2_FILE = Join-Path $script:OutDir 'p2_paddle.txt'
    Write-Log "starting PC $Role -> $(if ($Role -eq 'client') { "${TargetIp}:${PortHost} (local :${PortClient})" } else { "local :${PortHost} (peer :${PortClient})" }), synth=$(Split-Path -Leaf $SynthPath), user-data=$UserData"
    if (-not (Test-Path $script:Exe)) { throw "Game exe not found: $($script:Exe) (run with -Build first)" }
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $p = Start-Process -FilePath $script:Exe -ArgumentList $a -WorkingDirectory $script:GameDir -WindowStyle Hidden -PassThru
    # Busy-poll for the window handle and hand it to the background Hider immediately.
    # (Synchronous style calls here would deadlock: the game thread does not pump during
    # startup/handshake - see E2E.Hider in the Cap type block.)
    $hwin = [IntPtr]::Zero
    while ($sw.ElapsedMilliseconds -lt 12000) {
        $p.Refresh(); $hwin = $p.MainWindowHandle
        if ($hwin -ne [IntPtr]::Zero) { break }
        Start-Sleep -Milliseconds 2
    }
    if ($hwin -ne [IntPtr]::Zero) {
        $hider = New-Object E2E.Hider $hwin; $hider.Start(); $script:Hiders[$p.Id] = $hider
        Write-Log "PC $Role window hide-thread armed pid=$($p.Id) appearMs=$($sw.ElapsedMilliseconds) fgIsGame=$([E2E.Cap]::GetForegroundWindow() -eq $hwin) fg='$(Get-ForegroundText)'"
    } else {
        Write-Log "PC $Role window handle not seen within 12s (continuing; Assert runs at capture time)" 'WARN'
    }
    return $p
}
function Wait-PcLogReady {
    param([string]$UserDataDir, [string]$RoleTag, [int]$TimeoutSec = 40)
    $TimeoutSec = [Math]::Min($TimeoutSec, (Get-RemainingSec))
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        $cand = Pc-FindLog $UserDataDir
        if ($cand -and (Test-Path $cand) -and (Pc-LogCount $cand "[netplay] initialized role=$RoleTag") -gt 0) { return $cand }
        Start-Sleep -Milliseconds 400
    }
    return ''
}
function Wait-LogCount {
    param([string]$LogPath, [string]$Literal, [int]$TimeoutSec = 30, [int]$Baseline = 0, [int]$AtLeast = 1, [string]$What = '')
    $TimeoutSec = [Math]::Min($TimeoutSec, (Get-RemainingSec))
    $want = $Baseline + $AtLeast
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        if ((Pc-LogCount $LogPath $Literal) -ge $want) { return $true }
        Start-Sleep -Milliseconds 350
    }
    Write-Log "TIMEOUT waiting PC log '$Literal' (have $(Pc-LogCount $LogPath $Literal), want $want) $What" 'WARN'
    return $false
}

# ----------------------------------------------------------------------------------------------- unified host-log access
function Get-HostLogCount {
    param([string]$Literal)
    if ($Mode -eq 'quest') { return Q-LogCount $Literal }
    return Pc-LogCount $script:HostLog $Literal
}
function Wait-HostLog {
    param([string]$Literal, [int]$TimeoutSec = 30, [int]$Baseline = 0, [int]$AtLeast = 1, [string]$What = '')
    $TimeoutSec = [Math]::Min($TimeoutSec, (Get-RemainingSec))
    $want = $Baseline + $AtLeast
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        if ((Get-HostLogCount $Literal) -ge $want) { return $true }
        Start-Sleep -Milliseconds 350
    }
    Write-Log "TIMEOUT waiting host log '$Literal' (have $(Get-HostLogCount $Literal), want $want) $What" 'WARN'
    return $false
}
function Get-HostGrep {
    param([string]$Pattern, [int]$Last = 40)
    if ($Mode -eq 'quest') {
        if (-not $script:QuestLog) { return @() }
        $out = Adb-Sh "tail -c 4000000 '$($script:QuestLog)' | tr -d '\000' | grep -a -E '$Pattern' | tail -n $Last"
        if (-not $out) { return @() }
        return @($out -split "`n")
    } else {
        if (-not $script:HostLog -or -not (Test-Path $script:HostLog)) { return @() }
        return @(Select-String -Path $script:HostLog -Pattern $Pattern | Select-Object -Last $Last | ForEach-Object { $_.Line })
    }
}
function Get-HostFlowState {
    if ($Mode -eq 'quest') { return Q-GetState }
    return Pc-GetState (Join-Path $script:OutDir 'p1_userdata')
}
function Show-FlowTail {
    param([string]$Label)
    $lines = Get-HostGrep 'pngflow|wipe type 6|replay skipped|createScene' -Last 10
    foreach ($l in $lines) { Write-Log "  [$Label] $($l.Trim())" }
}

# ----------------------------------------------------------------------------------------------- unified player input
function Set-Pointer {
    param([int]$Player, [string]$X, [string]$Y)
    if ($Player -eq 1 -and $Mode -eq 'quest') { Q-Pointer $X $Y; return }
    if ($Player -eq 1) { $script:P1S.mouse = "$X,$Y" } else { $script:P2S.mouse = "$X,$Y" }
    Sync-Synth $Player
    Write-Log "P$Player pointer ($X,$Y)"
}
function Press-Player {
    param([int]$Player, [string]$Buttons, [int]$HoldMs = 320)
    if ($Player -eq 1 -and $Mode -eq 'quest') {
        Q-Inject $Buttons
        Start-Sleep -Milliseconds ([Math]::Max($HoldMs, 320))
        return
    }
    $state = if ($Player -eq 1) { $script:P1S } else { $script:P2S }
    $state.hold = $Buttons
    Sync-Synth $Player
    Write-Log "P$Player hold=$Buttons"
    Start-Sleep -Milliseconds $HoldMs
    $state.hold = ''
    Sync-Synth $Player
    Start-Sleep -Milliseconds 100
}
function Press-Both {
    # Both players hold the chord at the same time (the scene-11 Start card shows one list entry per player).
    param([string]$Buttons, [int]$HoldMs = 320)
    if ($Mode -eq 'quest') {
        Q-Inject $Buttons
        $script:P2S.hold = $Buttons
        Sync-Synth 2
        Write-Log "P2 hold=$Buttons"
        Start-Sleep -Milliseconds ([Math]::Max($HoldMs, 380))
        $script:P2S.hold = ''
        Sync-Synth 2
        return
    }
    $script:P1S.hold = $Buttons
    $script:P2S.hold = $Buttons
    Sync-Synth 1
    Sync-Synth 2
    Write-Log "P1+P2 hold=$Buttons"
    Start-Sleep -Milliseconds $HoldMs
    $script:P1S.hold = ''
    $script:P2S.hold = ''
    Sync-Synth 1
    Sync-Synth 2
    Start-Sleep -Milliseconds 100
}
function T-Wait {
    # Mode-scaled fixed wait: PC pairs run at 60 fps, the Quest lockstep at ~30-34 fps with longer scene fades.
    param([int]$PcMs, [int]$QuestMs = 0)
    if (-not $QuestMs) { $QuestMs = $PcMs }
    Start-Sleep -Milliseconds $(if ($Mode -eq 'quest') { $QuestMs } else { $PcMs })
}
function Hover-Press {
    param([int]$Player, [string]$X, [string]$Y, [string]$Buttons = 'a', [int]$HoverMs = 1200, [int]$HoldMs = 300)
    Set-Pointer -Player $Player -X $X -Y $Y
    Start-Sleep -Milliseconds $HoverMs
    Press-Player -Player $Player -Buttons $Buttons -HoldMs $HoldMs
}
function Set-Swing {
    # Desktop players only: hold a quick MotionPlus swing (yaw,pitch in -1..1) for HoldMs.
    param([int]$Player, [string]$Swing = '1,0', [string]$Hold = '', [int]$HoldMs = 300)
    $state = if ($Player -eq 1) { $script:P1S } else { $script:P2S }
    $state.swing = $Swing
    if ($Hold) { $state.hold = $Hold }
    Sync-Synth $Player
    Write-Log "P$Player swing=$Swing hold=$Hold"
    Start-Sleep -Milliseconds $HoldMs
    $state.swing = '0,0'
    $state.hold = ''
    Sync-Synth $Player
}

# ----------------------------------------------------------------------------------------------- captures
function Capture-Both {
    param([string]$Name)
    if ($Mode -eq 'quest') {
        [void](Q-Capture "quest_$Name")
        if ($script:PcProc) { [void](Capture-PcWindow -Process $script:PcProc -Name "pc_$Name") }
    } else {
        if ($script:PcHostProc) { [void](Capture-PcWindow -Process $script:PcHostProc -Name "host_$Name") }
        if ($script:PcProc) { [void](Capture-PcWindow -Process $script:PcProc -Name "client_$Name") }
    }
}

# ----------------------------------------------------------------------------------------------- build helpers
function Sync-VerifyRuntime {
    # Hash-verify EVERY source runtime + aurora-main\lib file against the kit copy and copy any mismatch.
    # Covers robocopy misses (timestamps, locked files) for resort_wiimote_kbm.cpp, wsr_vr_*.cpp/.h, window.cpp, etc.
    $fixed = 0; $total = 0
    foreach ($sub in @('src\runtime', 'src\aurora-main\lib')) {
        $srcDir = Join-Path $script:Repo $sub
        $dstDir = Join-Path $script:Kit $sub
        if (-not (Test-Path $srcDir)) { continue }
        $files = @(Get-ChildItem $srcDir -Recurse -File | Where-Object { $_.FullName -notmatch '\\build\\' })
        $total += $files.Count
        foreach ($f in $files) {
            $rel = $f.FullName.Substring($srcDir.Length).TrimStart('\')
            $dst = Join-Path $dstDir $rel
            $same = $false
            if (Test-Path $dst) {
                $same = ((Get-FileHash $f.FullName -Algorithm MD5).Hash -eq (Get-FileHash $dst -Algorithm MD5).Hash)
            }
            if (-not $same) {
                New-Item -ItemType Directory -Force (Split-Path $dst -Parent) | Out-Null
                Copy-Item $f.FullName $dst -Force; $fixed++
                Write-Log "source sync fixed: $sub\$rel"
            }
        }
    }
    Write-Log "source sync verified: $total files, $fixed copied"
    return $fixed
}
function Invoke-Build {
    Write-Log '== syncing source runtime into kit'
    $srcRuntime = Join-Path $script:Repo 'src\runtime'
    $dstRuntime = Join-Path $script:Kit 'src\runtime'
    $rc = robocopy $srcRuntime $dstRuntime /E /NJH /NJS /NP /NFL /NDL /XD build
    if ($LASTEXITCODE -ge 8) { throw "robocopy runtime sync failed ($LASTEXITCODE)" }
    [void](Sync-VerifyRuntime)
    Write-Log '== desktop build (cmake target WiiCompiled)'
    if (-not (Test-Path (Join-Path $script:Kit 'build\win-vulkan\CMakeCache.txt'))) { throw "desktop build not configured (missing kit\build\win-vulkan\CMakeCache.txt); configure it once via the builder" }
    $env:PATH = "$script:Kit\tools\portable-tools\llvm-mingw\bin;$script:Kit\tools\portable-tools\Ninja;$script:Kit\tools\portable-tools\CMake\bin;$env:PATH"
    $out = & cmake --build (Join-Path $script:Kit 'build\win-vulkan') --target WiiCompiled -j 8 2>&1
    if ($LASTEXITCODE -ne 0) { $out | Select-Object -Last 25 | ForEach-Object { Write-Log $_ 'ERROR' }; throw 'desktop build failed' }
    Stop-StrayGameProcesses 'before exe deploy'
    Copy-Item (Join-Path $script:Kit 'build\win-vulkan\ViiSportsResort.exe') $script:Exe -Force
    if (-not (Test-Path $script:Exe)) { throw "desktop exe deploy failed ($($script:Exe))" }
    Write-Log 'desktop exe deployed'
}
function Invoke-QuestBuildInstall {
    Write-Log '== Quest APK build + install (quest_build.ps1 -Install)'
    # quest_build.ps1 builds from the kit tree - make sure the kit runtime is fully synced first.
    [void](Sync-VerifyRuntime)
    $prevEAP = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
    $qc = -1
    try {
        & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $script:Kit 'tools\quest_build.ps1') -Install *> (Join-Path $script:OutDir 'quest_build.txt')
        $qc = $LASTEXITCODE
    } finally { $ErrorActionPreference = $prevEAP }
    if ($qc -ne 0) { throw "Quest APK build/install failed ($qc); see $(Join-Path $script:OutDir 'quest_build.txt')" }
    $apk = Join-Path $script:Kit 'src\android\app\build\outputs\apk\debug\app-debug.apk'
    if (-not (Test-Path $apk)) { throw "Quest APK missing after build: $apk" }
    Copy-Item $apk (Join-Path $script:Workspace 'ViiSportsResort-quest.apk') -Force
    Write-Log 'Quest APK built, installed and copied to ViiSportsResort-quest.apk'
}

# ----------------------------------------------------------------------------------------------- scenario steps
function Invoke-MenusToScene11 {
    # Verified flow (NOTES.md 2026-12-30, live log order): Title + Game Select + Table Tennis submenu + match
    # info card all live in scene 2; scene 3 is the shared "Select players / Confirm" (MiiSelect) scene; the
    # match itself is scene 11.
    #   Title: A+B (P1)                          -> Game Select grid
    #   pointer (-0.15, 0.05) + A                -> Table Tennis submenu
    #   pointer (-0.15,-0.20) + A                -> "Table Tennis Match" info card
    #   A                                         -> createScene id=3 (Select players)
    #   pointer (-0.15,-0.20) + A                -> Confirm (Player 1 / Player 2)
    #   pointer ( 0.27, 0.36) + A                -> createScene id=11
    $p1 = 1
    Write-Log 'title: A+B on player 1'
    Press-Player -Player $p1 -Buttons 'a+b' -HoldMs 380
    T-Wait -PcMs 4500 -QuestMs 7000
    Capture-Both '01_gameselect'

    Write-Log 'Game Select -> Table Tennis (-0.15, 0.05) + A'
    Hover-Press -Player $p1 -X '-0.15' -Y '0.05' -Buttons 'a' -HoverMs 1500
    T-Wait -PcMs 3500 -QuestMs 6000
    Capture-Both '02_table_tennis_menu'

    Write-Log 'Table Tennis submenu -> Match (-0.15, -0.20) + A'
    Hover-Press -Player $p1 -X '-0.15' -Y '-0.20' -Buttons 'a' -HoverMs 1500
    T-Wait -PcMs 3500 -QuestMs 6000
    Capture-Both '03_match_card'

    # --- match info card: A -> Select players (scene 3) ---
    $c3 = Get-HostLogCount 'createScene id=3'
    $ok = $false
    for ($try = 0; $try -lt 4 -and -not $ok; $try++) {
        if ((Get-RemainingSec) -le 5) { Write-Log 'global deadline near; stopping scene-3 attempts' 'WARN'; break }
        Write-Log "match info card: A (attempt $($try + 1))"
        Press-Player -Player $p1 -Buttons 'a' -HoldMs 300
        $ok = Wait-HostLog 'createScene id=3' -TimeoutSec 14 -Baseline $c3 -AtLeast 1 -What 'Select players (scene 3)'
        if (-not $ok) { T-Wait -PcMs 2500 -QuestMs 4000 }
    }
    Add-Check 'match info card -> Select players (createScene id=3)' $ok
    if (-not $ok) { return $false }
    T-Wait -PcMs 3000 -QuestMs 5000
    Capture-Both '04_select_players'

    # --- Select players: "2 players" tile hovered at (-0.15,-0.20), A -> Select a Mii for player 1 ---
    Write-Log 'Select players: 2 players (-0.15, -0.20) + A'
    Hover-Press -Player $p1 -X '-0.15' -Y '-0.20' -Buttons 'a' -HoverMs 1300
    T-Wait -PcMs 3200 -QuestMs 5500
    Capture-Both '05_select_mii_p1'

    # --- Select a Mii for player 1: first Mii tile of the grid (-0.54, -0.10) + A ---
    Write-Log 'Select a Mii for player 1: tile (-0.54, -0.10) + A'
    Hover-Press -Player $p1 -X '-0.54' -Y '-0.10' -Buttons 'a' -HoverMs 1300
    T-Wait -PcMs 3200 -QuestMs 5500
    Capture-Both '06_after_mii_p1'

    # --- Select playing style for player 1: Left-handed (-0.35,-0.10) + A ---
    # (live flow 2026-12-30, host_06_after_mii_p1.png: after the P1 Mii the game asks for the
    #  play style. The old script's "P2 tile" press was consumed here and stranded the run on
    #  the P2 Mii screen, so Confirm at (0.27,0.36) never landed.)
    Write-Log 'Select playing style (P1): Left-handed (-0.35, -0.10) + A'
    Hover-Press -Player $p1 -X '-0.35' -Y '-0.10' -Buttons 'a' -HoverMs 1300
    T-Wait -PcMs 3000 -QuestMs 5000
    Capture-Both '06b_style_p1'

    # --- Select a Mii for player 2: tile (-0.29,-0.10) via P2, then P1 at the same coords ---
    # (if the P2 press already advanced, P1's press lands in the P2 Left-handed style box - also correct)
    Write-Log 'Select a Mii for player 2: P2 tile (-0.29, -0.10) + A, then P1 fallback at same coords'
    Hover-Press -Player 2 -X '-0.29' -Y '-0.10' -Buttons 'a' -HoverMs 1300
    Set-Pointer -Player $p1 -X '-0.29' -Y '-0.10'
    Press-Player -Player $p1 -Buttons 'a' -HoldMs 300
    T-Wait -PcMs 3000 -QuestMs 5000
    Capture-Both '06c_mii_p2'

    # --- Select playing style for player 2: Left-handed (-0.35,-0.10) + A ---
    Write-Log 'Select playing style (P2): Left-handed (-0.35, -0.10) + A'
    Hover-Press -Player 2 -X '-0.35' -Y '-0.10' -Buttons 'a' -HoverMs 1300
    T-Wait -PcMs 3000 -QuestMs 5000
    Capture-Both '06d_style_p2'
    Capture-Both '07_confirm'

    # --- Confirm: dismiss the "Player N will be added to the player list" dialog, then OK ---
    # (live flow 2026-12-30: after the P2 style an info dialog waits for A; the Confirm screen
    #  then shows Change Mii / OK. The hand cursor sits on OK at synth (0.27,0.36), but sequential
    #  single-player presses did not start scene 11 - simultaneous both-player holds first.)
    # Two info dialogs queue here ("Player 2 will be added..." then the Mii-erase notice);
    # both-player presses dismiss them regardless of which player each dialog expects.
    Write-Log 'Confirm dialogs: both A to dismiss player-list dialogs'
    Press-Both -Buttons 'a' -HoldMs 400
    T-Wait -PcMs 2500 -QuestMs 4000
    Press-Both -Buttons 'a' -HoldMs 400
    T-Wait -PcMs 2500 -QuestMs 4000
    Capture-Both '07b_confirm_screen'
    # Ready-up hypothesis: each player presses A pointing at their own card, then OK.
    Write-Log 'Confirm ready-up: P1 on P1 card (-0.44,-0.04) + A, P2 on P2 card (0.24,-0.08) + A'
    Set-Pointer -Player 1 -X '-0.44' -Y '-0.04'
    Set-Pointer -Player 2 -X '0.24' -Y '-0.08'
    Start-Sleep -Milliseconds 900
    Press-Player -Player 1 -Buttons 'a' -HoldMs 350
    Press-Player -Player 2 -Buttons 'a' -HoldMs 350
    $c11 = Get-HostLogCount 'createScene id=11'
    $ok = $false
    $confirmAttempts = @(
        @{ X = '0.37'; Y = '0.47'; Who = 'both' },
        @{ X = '0.37'; Y = '0.47'; Who = 'p1' },
        @{ X = '0.27'; Y = '0.36'; Who = 'both' }
    )
    for ($try = 0; $try -lt $confirmAttempts.Count -and -not $ok; $try++) {
        if ((Get-RemainingSec) -le 8) { Write-Log 'global deadline near; stopping Confirm attempts' 'WARN'; break }
        $ca = $confirmAttempts[$try]
        Write-Log "Confirm: OK ($($ca.X),$($ca.Y)) who=$($ca.Who) (attempt $($try + 1))"
        Set-Pointer -Player 1 -X $ca.X -Y $ca.Y
        Set-Pointer -Player 2 -X $ca.X -Y $ca.Y
        Start-Sleep -Milliseconds 1200
        if ($ca.Who -eq 'both') { Press-Both -Buttons 'a' -HoldMs 500 }
        else { Press-Player -Player 1 -Buttons 'a' -HoldMs 500 }
        $ok = Wait-HostLog 'createScene id=11' -TimeoutSec 12 -Baseline $c11 -AtLeast 1 -What 'Table Tennis scene 11'
        if (-not $ok) { Capture-Both "07_confirm_retry$try"; T-Wait -PcMs 1500 -QuestMs 3000 }
    }
    Add-Check 'Confirm OK -> Table Tennis scene 11' $ok
    if ($ok) {
        if ($Mode -eq 'quest' -and $script:ClientLog) {
            $sentinel = Wait-LogCount $script:ClientLog 'createScene id=11' -TimeoutSec 20 -What 'PC client scene 11'
            Add-Check 'PC client also in scene 11' $sentinel
        } elseif ($Mode -eq 'pc' -and $script:ClientLog) {
            $sentinel = Wait-LogCount $script:ClientLog 'createScene id=11' -TimeoutSec 15 -What 'PC client scene 11'
            Add-Check 'PC client also in scene 11' $sentinel
        }
    }
    return $ok
}

function Invoke-StartAndPrompt {
    # Start card ("Hold the Wii Remote and press A and B") then the 2P prompt ("Point the Wii Remote at the screen and
    # press A."): each player must point inside their own split-screen pane and press A.
    Start-Sleep -Seconds 3
    Capture-Both '06_scene11_start'
    Write-Log 'scene 11: Start card A+B on both players'
    Press-Both -Buttons 'a+b' -HoldMs 420
    Start-Sleep -Seconds 3
    Capture-Both '07_after_start_card'

    Write-Log '2P prompt: each player wiggles inside own pane, parks steady + A'
    $passed = $false
    for ($try = 0; $try -lt 10 -and -not $passed; $try++) {
        if ((Get-RemainingSec) -le 5) { Write-Log 'global deadline near; stopping prompt attempts' 'WARN'; break }
        $yTarget = if (($try % 2) -eq 0) { '-0.06' } else { '-0.12' }
        # Brief in-pane sweep wakes IR tracking, then park still so calibration arrows turn ready before A.
        Set-Pointer -Player 1 -X '-0.45' -Y $yTarget
        Set-Pointer -Player 2 -X '0.45' -Y $yTarget
        Start-Sleep -Milliseconds 140
        Set-Pointer -Player 1 -X '-0.51' -Y $yTarget
        Set-Pointer -Player 2 -X '0.51' -Y $yTarget
        Start-Sleep -Milliseconds 500
        Press-Player -Player 1 -Buttons 'a' -HoldMs 300
        Start-Sleep -Milliseconds 150
        Press-Player -Player 2 -Buttons 'a' -HoldMs 320
        $deadline = (Get-Date).AddSeconds(2.5)
        while ((Get-Date) -lt $deadline) {
            $st = Get-HostFlowState
            if ($st -and $st.event -and ($st.event -in @('serve', 'rally'))) { $passed = $true; break }
            Start-Sleep -Milliseconds 250
        }
    }
    $st = Get-HostFlowState
    if ($st) { Write-Log "flow state after prompt: event=$(if ($st.event) { $st.event } else { '?' }) state=$(if ($st.state) { $st.state } else { '?' }) points=$(if ($st.points) { $st.points } else { '0' })" }
    Show-FlowTail 'prompt'
    Start-Sleep -Milliseconds 800
    Capture-Both '08_match_live'
    Add-Check '2P start prompt cleared (match flow started)' $passed
    return $passed
}

function Invoke-P1ServeQuest {
    # A tosses the ball and the VR paddle meets it. The headset's controllers are idle/untracked during
    # unattended runs, so the debug prop debug.wiicompiled.pngpaddle (PngPaddleModelWorld, scene 11) hovers the
    # paddle at P1's serve spot facing up: the tossed ball rises into the face (ball trace, run 21:29:
    # first serve of the match tossed from x=-4.41, z=-17.06; after a point the left-handed server stands at
    # x=+4.61, z=-17.06). Try the expected spot, then the other one on a re-toss; serve guidance fixes the shot.
    $contactBefore = Get-HostLogCount 'png paddle contact'
    Set-Pointer -Player 1 -X '-0.51' -Y '-0.06'
    Start-Sleep -Milliseconds 200
    # The A toss only counts in the rally step (0x804809B8, the serve prompt); wait for it after a replay/end.
    $until = (Get-Date).AddSeconds(5)
    while ((Get-Date) -lt $until) {
        $st = Get-HostFlowState
        if ($st -and $st.state -and ("$($st.state)" -match '804809b8')) { break }
        Start-Sleep -Milliseconds 300
    }
    $spots = if ($script:P1FirstServeDone) {
        @(@('4.61', '5.40', '-17.06'), @('-4.10', '5.40', '-17.15'))
    } else {
        @(@('-4.10', '5.40', '-17.15'), @('4.61', '5.40', '-17.06'))
    }
    foreach ($sp in $spots) {
        $S = Next-Seq
        $s1 = $S + 1; $s2 = $S + 2
        $cmd = "setprop debug.wiicompiled.pngpaddle ${s1}:$($sp[0]),$($sp[1]),$($sp[2]),0,1,0; sleep 0.25; " +
               "setprop debug.wiicompiled.inject ${s2}:a"
        Adb-Sh $cmd | Out-Null
        $script:Seq = $s2
        $deadline = (Get-Date).AddMilliseconds(2300)
        $hit = $false
        while ((Get-Date) -lt $deadline) {
            Start-Sleep -Milliseconds 240
            if ((Get-HostLogCount 'png paddle contact') -gt $contactBefore) { $hit = $true; break }
        }
        if ($hit) {
            $script:P1FirstServeDone = $true
            Start-Sleep -Milliseconds 300
            return $true
        }
        Start-Sleep -Milliseconds 250
    }
    return $false
}

function Invoke-DesktopServe {
    # Netplay P2 serve from the desktop client (Quest-host mode). The desktop's vanilla Wii Remote racket cannot
    # reliably strike the high toss, so both peers write the same harness paddle pose (debug.wiicompiled.pngpaddle2
    # prop on the Quest host for P2's controller, WSR_PNGPADDLE2_FILE on the desktop client for its own P2):
    # P2's serve toss rises in P2's frame at (-4.42, y, -17.06) = world (4.42, y, 17.06); the paddle waits at
    # world (4.42, 5.40, 17.06) facing up, so the rising ball enters the face slab at y ~ 4.27 and the serve
    # guidance takes over. A is tapped through the P2 synth file (virtual Wii Remote), like the other P2 inputs.
    param([int]$Player)
    $state = if ($Player -eq 1) { $script:P1S } else { $script:P2S }
    $flowBefore = Get-HostLogCount 'pngflow'
    $sc0 = Get-HostFlowState
    $score0 = if ($sc0 -and $sc0.ContainsKey('score1')) { [int]$sc0.score1 + [int]$sc0.score2 } else { 0 }
    # The A toss only counts in the rally step (the serve prompt); wait for it after the replay/end steps.
    $until = (Get-Date).AddSeconds(5)
    while ((Get-Date) -lt $until) {
        $st = Get-HostFlowState
        if ($st -and $st.state -and ("$($st.state)" -match '804809b8')) { break }
        Start-Sleep -Milliseconds 300
    }
    if ($Player -eq 2 -and $Mode -eq 'quest') {
        # Toss spots (ball trace, run 22:01): P2's first serve of the match is tossed from world (4.42, y, 17.10)
        # (intro stance); after that point P2 serves from (-4.61, y, 17.10). Try the expected spot, then the other.
        $spots = if ($script:P2FirstServeDone) {
            @(@('-4.61', '5.40', '17.10'), @('4.42', '5.40', '17.10'))
        } else {
            @(@('4.42', '5.40', '17.10'), @('-4.61', '5.40', '17.10'))
        }
        foreach ($sp in $spots) {
            $S = Next-Seq
            $spec = "$($S + 1):$($sp[0]),$($sp[1]),$($sp[2]),0,1,0"
            [System.IO.File]::WriteAllText((Join-Path $script:OutDir 'p2_paddle.txt'), $spec + "`n")
            Adb-Sh "setprop debug.wiicompiled.pngpaddle2 '$spec'" | Out-Null
            $script:Seq = $S + 1
            Start-Sleep -Milliseconds 450
            $state.swing = '0,0'
            $state.hold = 'a'
            Sync-Synth 2
            Start-Sleep -Milliseconds 150
            $state.hold = ''
            Sync-Synth 2
            Write-Log "P2 harness paddle at world ($($sp[0]),$($sp[1]),$($sp[2])) + A toss"
            $deadline = (Get-Date).AddSeconds(6)
            $ok = $false
            while ((Get-Date) -lt $deadline) {
                Start-Sleep -Milliseconds 350
                $st = Get-HostFlowState
                $score1 = if ($st -and $st.ContainsKey('score1')) { [int]$st.score1 + [int]$st.score2 } else { 0 }
                if ($score1 -gt $score0) {
                    Write-Log "P2 serve scored (score=$($st.score1)-$($st.score2))"
                    $script:P2FirstServeDone = $true
                    $ok = $true
                    break
                }
            }
            if ($ok) { break }
        }
        # Clear the P2 harness paddle so it cannot touch a later rally ball.
        [System.IO.File]::WriteAllText((Join-Path $script:OutDir 'p2_paddle.txt'), "off`n")
        Adb-Sh 'setprop debug.wiicompiled.pngpaddle2 off' | Out-Null
        return $ok
    }
    # Fallback (non-Quest modes): vanilla virtual-remote swings.
    if ($Player -eq 1) { Set-Pointer -Player 1 -X '-0.5' -Y '0.0' } else { Set-Pointer -Player 2 -X '0.5' -Y '0.0' }
    $attempts = @(
        @{ snap = '-1,0'; waitMs = 2400 },
        @{ snap = '0,-1'; waitMs = 2200 },
        @{ snap = '1,0';  waitMs = 2700 },
        @{ snap = '0,-1'; waitMs = 3000 }
    )
    foreach ($att in $attempts) {
        $state.swing = '0,0'
        $state.hold = 'a'
        Sync-Synth $Player
        Start-Sleep -Milliseconds 150
        $state.hold = ''
        Sync-Synth $Player
        Start-Sleep -Milliseconds $att.waitMs
        $state.swing = $att.snap
        Sync-Synth $Player
        Write-Log "P$Player toss -> swing=$($att.snap) (wait=$($att.waitMs)ms)"
        Start-Sleep -Milliseconds 360
        $state.swing = '0,0'
        Sync-Synth $Player
        Start-Sleep -Milliseconds 2200
        $st = Get-HostFlowState
        $score1 = if ($st -and $st.ContainsKey('score1')) { [int]$st.score1 + [int]$st.score2 } else { 0 }
        if ($score1 -gt $score0 -or ((Get-HostLogCount 'pngflow') -gt $flowBefore)) { return $true }
    }
    return $false
}

function Invoke-ServeLoop {
    $deadline = if ($script:Deadline) { $script:Deadline } else { (Get-Date).AddSeconds($TimeoutSeconds) }
    $round = 0
    $hitsP1 = 0; $hitsP2 = 0
    # Real scores from the match object (*(ref+384) +32/+36, exported in png_state.txt as score1/score2)
    $scoreOf = {
        param($s)
        if ($s -and $s.ContainsKey('score1') -and $s.ContainsKey('score2')) {
            return @([int]$s.score1, [int]$s.score2)
        }
        return @(0, 0)
    }
    while ((Get-Date) -lt $deadline) {
        $st = Get-HostFlowState
        $sc = & $scoreOf $st
        $points = $sc[0] + $sc[1]
        if ($points -ge $TargetPoints) { break }
        $round++
        if ($round -gt $MaxServeRounds) { Write-Log "serve rounds exhausted ($MaxServeRounds), score=$($sc[0])-$($sc[1])" 'WARN'; break }
        Write-Log "serve round $round (score=$($sc[0])-$($sc[1]) state=$(if ($st) { "$($st.event) $($st.state)" } else { '?' }))"
        $ptsBefore = $points
        $flowBefore = Get-HostLogCount 'pngflow'
        # Table Tennis serve alternates every two points; whoever is not serving only tries a return.
        $server = if (([Math]::Floor($points / 2)) % 2 -eq 0) { 1 } else { 2 }
        if ($Mode -eq 'quest' -and $server -eq 1) {
            $hit = Invoke-P1ServeQuest
            if ($hit) { $hitsP1++; Write-Log 'P1 serve hit the ball' }
            else { Write-Log 'P1 serve did not log a paddle hit' 'WARN' }
        } elseif ($Mode -eq 'pc' -and $server -eq 1) {
            $hit = Invoke-DesktopServe -Player 1
            if ($hit) { $hitsP1++; Write-Log 'P1 desktop serve hit the ball' }
            else { Write-Log 'P1 desktop serve did not log a paddle hit' 'WARN' }
        } else {
            # Player 2 serves on the PC (synthetic input)
            $hit = Invoke-DesktopServe -Player 2
            if ($hit) { $hitsP2++; Write-Log 'P2 serve hit the ball' }
            else { Write-Log 'P2 serve did not log a paddle hit' 'WARN' }
        }
        # Wait for a point to be scored: the score changes (lets and faults that do not score leave it).
        $waitEnd = (Get-Date).AddSeconds([Math]::Min(10, (Get-RemainingSec)))
        $scored = $false
        while ((Get-Date) -lt $waitEnd) {
            Start-Sleep -Milliseconds 400
            $st2 = Get-HostFlowState
            $sc2 = & $scoreOf $st2
            if (($sc2[0] + $sc2[1]) -gt $ptsBefore) {
                Write-Log "point scored (score=$($sc2[0])-$($sc2[1]))"
                $scored = $true
                break
            }
        }
        $st2 = Get-HostFlowState
        $sc2 = & $scoreOf $st2
        if (-not $scored) {
            if ((Get-HostLogCount 'pngflow') -gt $flowBefore) { Show-FlowTail 'serve-round' }
            Start-Sleep -Milliseconds 600
        } else {
            if ($round -eq 1 -or ($sc2[0] + $sc2[1]) -ge $TargetPoints) { Capture-Both ("09_point_$($sc2[0])-$($sc2[1])") }
            Start-Sleep -Milliseconds 2500
        }
    }
    $st = Get-HostFlowState
    $sc = & $scoreOf $st
    $final = $sc[0] + $sc[1]
    Write-Log "serve loop finished: rounds=$round score=$($sc[0])-$($sc[1]) p1Hits=$hitsP1 p2Hits=$hitsP2"
    $script:Report.points = $final
    $script:Report.score_p1 = $sc[0]
    $script:Report.score_p2 = $sc[1]
    $script:Report.serve_hits_p1 = $hitsP1
    $script:Report.serve_hits_p2 = $hitsP2
    Capture-Both '10_end'
    return $final
}

function Invoke-LightMetrics {
    # Record stall/desync counters without failing the run (probe/match stages).
    $stalled = Get-HostLogCount 'stalled waiting'
    $desync = Get-HostLogCount 'DESYNC DETECTED'
    $peerLost = Get-HostLogCount 'peer lost'
    Write-Log "stage metrics (host): stalled=$stalled desync=$desync peerLost=$peerLost"
    $script:Report.stalled = $stalled
    $script:Report.desync = $desync
    $script:Report.peer_lost = $peerLost
}
function Invoke-FinalMetrics {
    param([int]$FinalPoints = 0)
    $stalled = Get-HostLogCount 'stalled waiting'
    $peerLost = Get-HostLogCount 'peer lost'
    $desync = Get-HostLogCount 'DESYNC DETECTED'
    Add-Check 'no lockstep stall during session' ($stalled -eq 0) "stalled=$stalled peerLost=$peerLost desync=$desync"
    $script:Report.stalled = $stalled
    $script:Report.peer_lost = $peerLost
    $script:Report.desync = $desync
    # flow events (debug telemetry)
    $flow = Get-HostGrep 'pngflow (init|serve|end|rally|point|result) ' -Last 30
    foreach ($l in $flow) { Write-Log "flow: $($l.Trim())" }
    # FPS samples on scene 11
    $fpsLines = Get-HostGrep 'guest-pace scn=11' -Last 80
    $fpsVals = @()
    foreach ($l in $fpsLines) { if ($l -match '\(([\d\.]+) fps\)') { $fpsVals += [double]$Matches[1] } }
    if ($fpsVals.Count -gt 0) {
        $avg = [Math]::Round(($fpsVals | Measure-Object -Average).Average, 2)
        $min = [Math]::Round(($fpsVals | Measure-Object -Minimum).Minimum, 2)
        $max = [Math]::Round(($fpsVals | Measure-Object -Maximum).Maximum, 2)
        Write-Log "host scene-11 pace (last $($fpsVals.Count) samples): avg=$avg fps min=$min max=$max"
        $script:Report.fps_avg = $avg; $script:Report.fps_min = $min; $script:Report.fps_max = $max
    }
    if ($Mode -eq 'quest' -and $script:ClientLog -and (Test-Path $script:ClientLog)) {
        $cStalled = Pc-LogCount $script:ClientLog 'stalled waiting'
        $cDesync = Pc-LogCount $script:ClientLog 'DESYNC DETECTED'
        Write-Log "PC client: stalled=$cStalled desync=$cDesync"
        $script:Report.client_stalled = $cStalled
        $script:Report.client_desync = $cDesync
    } elseif ($Mode -eq 'pc' -and $script:ClientLog -and (Test-Path $script:ClientLog)) {
        $cStalled = Pc-LogCount $script:ClientLog 'stalled waiting'
        $cDesync = Pc-LogCount $script:ClientLog 'DESYNC DETECTED'
        $cPeerLost = Pc-LogCount $script:ClientLog 'peer lost'
        Write-Log "PC client: stalled=$cStalled desync=$cDesync peerLost=$cPeerLost"
        $script:Report.client_stalled = $cStalled
        $script:Report.client_desync = $cDesync
        $script:Report.client_peer_lost = $cPeerLost
    }
}

# ----------------------------------------------------------------------------------------------- main flow
function Invoke-E2E {
    Write-Log "=== ViiSports netplay E2E: mode=$Mode stage=$Stage out=$($script:OutDir) ==="
    if ($Build) { Invoke-Build }
    if ($Mode -eq 'quest' -and -not (Test-Path $script:Adb)) { throw "adb not found: $($script:Adb) (pass -AdbPath)" }
    if ($Mode -eq 'quest') { Connect-Quest }
    if ($Build -and $Mode -eq 'quest') { Invoke-QuestBuildInstall }
    if (-not (Test-Path $script:Exe)) { throw "Game exe not found: $($script:Exe) (run with -Build first)" }
    # Arm the global scenario deadline AFTER builds (they may legitimately take minutes).
    # Every wait below clamps to it, so an outer harness timeout can no longer kill the run
    # mid-flight leaving orphan games and no report.json.
    $script:Deadline = (Get-Date).AddSeconds([Math]::Max(30, $TimeoutSeconds))
    Write-Log "scenario deadline: $($script:Deadline.ToString('HH:mm:ss')) (+$TimeoutSeconds s)"
    Stop-StrayGameProcesses 'pre-launch'

    Initialize-SynthFiles

    if ($Mode -eq 'quest') {
        # ---------- Quest host launch ----------
        $pre = Get-QuestWindowState
        if ($pre.Running) { & $script:Adb shell 'am force-stop org.viisports.quest' 2>$null | Out-Null; Start-Sleep -Milliseconds 800 }
        Q-InstallConfig
        foreach ($kv in @(@('debug.wiicompiled.fpslog', '1'), @('debug.wiicompiled.wiimotelog', '1'),
                @('debug.wiicompiled.pngflow', '1'), @('debug.wiicompiled.inject', '0:none'),
                @('debug.wiicompiled.pointer', '0:0,0'), @('debug.wiicompiled.pose6dof', 'off'),
                @('debug.wiicompiled.pngpaddle', 'off'), @('debug.wiicompiled.pngpaddle2', 'off'))) {
            Q-SetProp $kv[0] $kv[1]
        }
        $beforeLog = Adb-Sh "ls -td $($script:RemoteRoot)/Logs/base_* 2>/dev/null | head -n 1"
        & $script:Adb shell 'am start -n org.viisports.quest/.QuestActivity' 2>$null | Out-Null
        Write-Log 'Quest app launched; waiting for netplay host lobby'
        $ok = $false
        $deadline = (Get-Date).AddSeconds(45)
        if ($script:Deadline -and $script:Deadline -lt $deadline) { $deadline = $script:Deadline }
        while ((Get-Date) -lt $deadline) {
            Start-Sleep -Milliseconds 800
            $dir = Adb-Sh "ls -td $($script:RemoteRoot)/Logs/base_* 2>/dev/null | head -n 1"
            if ($dir -and $dir -ne $beforeLog) {
                $script:QuestLogDir = $dir
                $script:QuestLog = "$dir/console.log"
                if ((Q-LogCount '[netplay] initialized role=host') -gt 0) { $ok = $true; break }
            }
        }
        Add-Check 'Quest host reached netplay lobby' $ok
        if (-not $ok) { throw 'Quest did not reach the netplay host lobby (see pulled log)' }
        Write-Log "Quest log: $($script:QuestLog)"
        if ((Get-HostGrep 'pngflow' -Last 1).Count -gt 0) { Write-Log 'pngflow telemetry active on Quest' }

        # ---------- PC client (Player 2) ----------
        $pcUserData = Join-Path $script:OutDir 'p2_userdata'
        $seed = if ($NandSeedDir) { $NandSeedDir } else { Join-Path $script:GameDir 'UserData\NAND' }
        Set-Pointer -Player 2 -X '0.5' -Y '0.0'
        $script:PcProc = Start-PcPeer -Role 'client' -TargetIp $QuestIp -UserData $pcUserData -SynthPath $script:SynthP2 -SeedNand $seed
        $script:ClientLog = Wait-PcLogReady -UserDataDir $pcUserData -RoleTag 'client' -TimeoutSec 40
        Add-Check 'PC client reached netplay lobby' ([bool]$script:ClientLog)
        if (-not $script:ClientLog) { throw 'PC client did not reach the netplay client lobby' }
        Write-Log "PC client log: $($script:ClientLog)"
        Add-Check 'PC client runs without OpenXR' ((Pc-LogCount $script:ClientLog 'OpenXR disabled') -gt 0) '--no-vr desktop client'

        $qOk = Wait-HostLog 'handshake complete role=host' -TimeoutSec 40 -What 'Quest handshake'
        $cOk = Wait-LogCount $script:ClientLog 'handshake complete role=client' -TimeoutSec 40 -What 'PC handshake'
        Add-Check 'netplay handshake complete (Quest host + PC client)' ($qOk -and $cOk)
        if (-not ($qOk -and $cOk)) { throw 'netplay handshake did not complete' }
        $nandLines = Q-LogLines 'NAND sync mask' -TailBytes 300000 -Last 1
        Add-Check 'NAND sync decided by host' ($nandLines.Count -gt 0) (($nandLines | Select-Object -First 1) -replace '\s+', ' ')

        $qTitle = Wait-HostLog 'createScene id=2' -TimeoutSec 35 -What 'Quest title scene'
        $pTitle = Wait-LogCount $script:ClientLog 'createScene id=2' -TimeoutSec 35 -What 'PC title scene'
        Add-Check 'title scene 2 booted (Quest + PC)' ($qTitle -and $pTitle)
        if (-not ($qTitle -and $pTitle)) { throw 'title scene did not boot on both peers' }
        Start-Sleep -Seconds 3
        Capture-Both '00_title'
    } else {
        # ---------- PC mode: host (P1) + client (P2) on this PC ----------
        $hostDir = Join-Path $script:OutDir 'p1_userdata'
        $clientDir = Join-Path $script:OutDir 'p2_userdata'
        $seed = $NandSeedDir
        if (-not $seed) {
            $cand = Join-Path $script:GameDir 'UserData\NAND'
            if (Test-Path $cand) { $seed = $cand }
        }
        Set-Pointer -Player 1 -X '0.0' -Y '0.0'
        Set-Pointer -Player 2 -X '0.5' -Y '0.0'
        $script:PcHostProc = Start-PcPeer -Role 'host' -UserData $hostDir -SynthPath $script:SynthP1 -SeedNand $seed
        Start-Sleep -Milliseconds 1200
        $script:PcProc = Start-PcPeer -Role 'client' -TargetIp '127.0.0.1' -UserData $clientDir -SynthPath $script:SynthP2 -SeedNand $seed
        $script:HostLog = Wait-PcLogReady -UserDataDir $hostDir -RoleTag 'host' -TimeoutSec 40
        $script:ClientLog = Wait-PcLogReady -UserDataDir $clientDir -RoleTag 'client' -TimeoutSec 40
        Add-Check 'PC host reached netplay lobby' ([bool]$script:HostLog)
        Add-Check 'PC client reached netplay lobby' ([bool]$script:ClientLog)
        if (-not $script:HostLog -or -not $script:ClientLog) { throw 'PC peers did not reach the netplay lobby' }
        Write-Log "PC host log: $($script:HostLog)"
        Write-Log "PC client log: $($script:ClientLog)"
        $qOk = Wait-LogCount $script:HostLog 'handshake complete role=host' -TimeoutSec 35 -What 'host handshake'
        $cOk = Wait-LogCount $script:ClientLog 'handshake complete role=client' -TimeoutSec 35 -What 'client handshake'
        Add-Check 'netplay handshake complete (PC host + PC client)' ($qOk -and $cOk)
        if (-not ($qOk -and $cOk)) { throw 'PC handshake did not complete' }
        $hTitle = Wait-LogCount $script:HostLog 'createScene id=2' -TimeoutSec 35 -What 'host title'
        $cTitle = Wait-LogCount $script:ClientLog 'createScene id=2' -TimeoutSec 35 -What 'client title'
        Add-Check 'title scene 2 booted (host + client)' ($hTitle -and $cTitle)
        if (-not ($hTitle -and $cTitle)) { throw 'title scene did not boot on both PC peers' }
        Start-Sleep -Seconds 3
        Capture-Both '00_title'
    }

    # probe: dump title flow/input state then stop
    if ($Stage -eq 'connect') { return $true }

    # ---------- menus -> scene 11 ----------
    if (-not (Invoke-MenusToScene11)) { throw 'menu navigation did not reach Table Tennis scene 11' }
    if ($Stage -eq 'menus') { return $true }

    # ---------- scene 11: Start card + 2P prompt ----------
    $promptOk = Invoke-StartAndPrompt
    if ($Stage -eq 'probe') { Invoke-LightMetrics; Show-FlowTail 'probe'; return $true }
    if ($Stage -eq 'match') { Invoke-LightMetrics; return $true }
    if (-not $promptOk) { throw '2P start prompt was not cleared' }

    # ---------- serve / play ----------
    $finalPoints = Invoke-ServeLoop
    $needPoints = ($Stage -eq 'serve' -or $Stage -eq 'full')
    if ($Mode -eq 'quest') {
        Add-Check "match points reached $TargetPoints" ($finalPoints -ge $TargetPoints) "points=$finalPoints"
        if ($finalPoints -lt $TargetPoints) { throw "only $finalPoints/$TargetPoints points scored" }
    } else {
        # Desktop --no-vr has no VR 6DoF swept-blade hook; report scored points honestly without failing PC harness runs.
        $script:Report['pc_serve_points'] = $finalPoints
        Add-Check '(pc mode) serve loop exercised in live 2P match' $true "points=$finalPoints (VR 6DoF scoring requires -Mode quest)"
    }

    Invoke-FinalMetrics -FinalPoints $finalPoints

    # ---------- clean shutdown: closing the PC client must let the Quest exit ----------
    if (-not $KeepRunning) {
        if ($Mode -eq 'quest') {
            if ($script:PcProc -and -not $script:PcProc.HasExited) { Stop-Process -Id $script:PcProc.Id -Force -ErrorAction SilentlyContinue }
            $closed = $false
            for ($i = 0; $i -lt 25; $i++) {
                Start-Sleep -Seconds 1
                if (-not (Get-QuestWindowState).Running) { $closed = $true; break }
            }
            if ($closed -or (Get-HostLogCount 'peer lost') -gt 0) {
                Add-Check 'Quest exits cleanly after PC client closes' $true "closed=$closed peerLost=$(Get-HostLogCount 'peer lost')"
            } else {
                Add-Check 'Quest exits cleanly after PC client closes' $false 'app still running and no peer-lost log'
            }
        }
    }
    return $true
}

# ----------------------------------------------------------------------------------------------- entry point
$ok = $false
try {
    $ok = [bool](Invoke-E2E)
    if ($ok) { Add-Check 'E2E scenario completed' $true '' }
} catch {
    Write-Log "FATAL: $($_.Exception.Message)" 'ERROR'
    Add-Check 'E2E scenario completed' $false $_.Exception.Message
}
finally {
    # --- 1) preserve evidence first (each step isolated so nothing can skip the kills below) ---
    try {
        if ($Mode -eq 'quest') {
            if ($script:ClientLog) {
                try { Copy-Item $script:ClientLog (Join-Path $script:OutDir 'logs\client-console.log') -Force } catch {}
            }
            if ($script:QuestLog) {
                try { & $script:Adb pull $script:QuestLog (Join-Path $script:OutDir 'logs\quest-console.log') 2>$null | Out-Null } catch {}
                try { & $script:Adb shell "cat $($script:RemoteRoot)/png_state.txt 2>/dev/null" 2>$null | Out-File (Join-Path $script:OutDir 'logs\quest_png_state.txt') -Encoding utf8 } catch {}
            }
        } else {
            try { if ($script:HostLog) { Copy-Item $script:HostLog (Join-Path $script:OutDir 'logs\host-console.log') -Force } } catch {}
            try { if ($script:ClientLog) { Copy-Item $script:ClientLog (Join-Path $script:OutDir 'logs\client-console.log') -Force } } catch {}
            try { $hs = Join-Path $script:OutDir 'p1_userdata\png_state.txt'; if (Test-Path $hs) { Copy-Item $hs (Join-Path $script:OutDir 'logs\host_png_state.txt') -Force } } catch {}
        }
    } catch { Write-Log "cleanup logs: $($_.Exception.Message)" 'WARN' }
    # --- 2) stop hider threads ---
    try { foreach ($kv in $script:Hiders.GetEnumerator()) { try { $kv.Value.Stop() } catch {} } } catch {}
    # --- 3) ALWAYS terminate spawned PC peers (unless -KeepRunning; then unhide them for manual use) ---
    foreach ($p in @($script:PcProc, $script:PcHostProc)) {
        if (-not $p) { continue }
        try {
            $p.Refresh()
            if ($p.HasExited) { continue }
            if ($KeepRunning) {
                $hw = $p.MainWindowHandle
                if ($hw -ne [IntPtr]::Zero) {
                    $ut = [E2E.Cap]::UnhideThread($hw)
                    if (-not $ut.Join(3000)) { Write-Log "unhide still pending pid=$($p.Id) (window left invisible-alpha1)" 'WARN' }
                }
                Write-Log "KeepRunning: leaving pid=$($p.Id) running (unhidden where possible)"
            } else {
                Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
                if (-not $p.WaitForExit(5000)) { Write-Log "pid=$($p.Id) did not exit within 5s after Stop-Process" 'WARN' }
            }
        } catch { Write-Log "kill pid $($p.Id): $($_.Exception.Message)" 'WARN' }
    }
    # --- 4) Quest cleanup: props off, stop app (unless KeepRunning), ALWAYS restore Config.toml ---
    if ($Mode -eq 'quest') {
        try {
            Q-PoseOff; Q-PointerOff
            Q-SetProp 'debug.wiicompiled.pngpaddle' 'off'
            Q-SetProp 'debug.wiicompiled.pngpaddle2' 'off'
            Q-SetProp 'debug.wiicompiled.inject' '0:none'
            Q-SetProp 'debug.wiicompiled.pointer' 'off'
            Q-SetProp 'debug.wiicompiled.wiimotelog' '0'
            Q-SetProp 'debug.wiicompiled.pngflow' '0'
            Q-SetProp 'debug.wiicompiled.fpslog' '0'
        } catch { Write-Log "cleanup(quest props): $($_.Exception.Message)" 'WARN' }
        try {
            if (-not $KeepRunning) { & $script:Adb shell 'am force-stop org.viisports.quest' 2>$null | Out-Null }
            & $script:Adb shell 'am broadcast -a com.oculus.vrpowermanager.prox_close' 2>$null | Out-Null
        } catch { Write-Log "cleanup(quest stop): $($_.Exception.Message)" 'WARN' }
        try { Q-RestoreConfig; Write-Log 'Quest Config.toml restore attempted' } catch { Write-Log "cleanup(quest config): $($_.Exception.Message)" 'WARN' }
    }
    # --- 5) temp synth files ---
    try { Get-ChildItem $script:OutDir -Filter 'synth_*.tmp' -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue } catch {}
    # --- 6) report (always written, even if cleanup above partially failed) ---
    try {
        $failed = @($script:Checks | Where-Object { -not $_.Pass })
        $script:Report.mode = $Mode
        $script:Report.stage = $Stage
        $script:Report.checks = $script:Checks
        $script:Report.captures = $script:CaptureLog.ToArray()  # @($list) throws in PS 5.1 - ToArray() is safe
        $script:Report.success = ($ok -and $failed.Count -eq 0 -and $script:Checks.Count -gt 0)
        $json = $script:Report | ConvertTo-Json -Depth 6
        [System.IO.File]::WriteAllText((Join-Path $script:OutDir 'report.json'), $json, (New-Object System.Text.UTF8Encoding -ArgumentList $false))  # no BOM: strict JSON parsers reject PS 5.1 utf8 BOM
    } catch {
        Write-Log "report write failed: $($_.Exception.Message)" 'ERROR'
        $script:Report.success = $false
        try { [System.IO.File]::WriteAllText((Join-Path $script:OutDir 'report.json'), ('{"mode":"' + $Mode + '","stage":"' + $Stage + '","success":false,"error":"report-write-failed"}'), (New-Object System.Text.UTF8Encoding -ArgumentList $false)) } catch {}
    }
    $failedN = @($script:Checks | Where-Object { -not $_.Pass }).Count
    Write-Log ("=== E2E RESULT: {0} ({1} checks, {2} failed) out={3} ===" -f $(if ($script:Report.success) { 'PASS' } else { 'FAIL' }), $script:Checks.Count, $failedN, $script:OutDir) $(if ($script:Report.success) { 'INFO' } else { 'ERROR' })
}
if ($script:Report.success) { exit 0 } else { exit 1 }
