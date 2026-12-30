# Automated Meta Quest 3S control, profiling, and 6DoF/dimension verifier for ViiSports Resort.
# Uses documented Meta developer commands (com.oculus.vrpowermanager.prox_close / automation_disable)
# plus the app's own Android debug properties (debug.wiicompiled.fpslog, .inject, .pose6dof).
# Never bypasses SensorLockActivity (the physical privacy lock that requires pressing the power button).
#
# Examples:
#   powershell -ExecutionPolicy Bypass -File tools\quest_auto.ps1 -Action status
#   powershell -ExecutionPolicy Bypass -File tools\quest_auto.ps1 -Action launch -Solo
#   powershell -ExecutionPolicy Bypass -File tools\quest_auto.ps1 -Action profile -Seconds 20
#   powershell -ExecutionPolicy Bypass -File tools\quest_auto.ps1 -Action verify6dof
#   powershell -ExecutionPolicy Bypass -File tools\quest_auto.ps1 -Action inject -Button a
#   powershell -ExecutionPolicy Bypass -File tools\quest_auto.ps1 -Action capture -Out quest.png
#   powershell -ExecutionPolicy Bypass -File tools\quest_auto.ps1 -Action restore
#   powershell -ExecutionPolicy Bypass -File tools\quest_auto.ps1 -Action sleep

[CmdletBinding()]
param(
    [ValidateSet('status', 'wake', 'launch', 'stop', 'capture', 'inject', 'profile', 'verify6dof', 'restore', 'sleep')]
    [string]$Action = 'status',
    [switch]$Solo,
    [string]$Button = 'a',
    [int]$Seconds = 15,
    [string]$Out = 'quest_capture.png'
)

$ErrorActionPreference = 'Stop'
$package = 'org.viisports.quest'
$activity = "$package/.QuestActivity"
$remoteRoot = "/sdcard/Android/data/$package/files/ViiSportsResort"
$sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
$adb = Join-Path $sdk 'platform-tools\adb.exe'

function Get-QuestState {
    $devs = (& $adb devices) | Select-Object -Skip 1 | Where-Object { $_ -match '\tdevice$' }
    if (-not $devs) { throw 'No Quest connected over adb.' }
    $power = (& $adb shell dumpsys power) | Select-String -Pattern 'mWakefulness=|mHoldingDisplaySuspendBlocker=' | Out-String
    $sensorLock = (& $adb shell dumpsys window) | Select-String -Pattern 'SensorLockActivity' | Select-Object -First 1
    $guardianDlg = (& $adb shell dumpsys window) | Select-String -Pattern 'GuardianDialogActivity' | Select-Object -First 1
    $proc = (& $adb shell ps -A) | Select-String -Pattern 'viisports' | Out-String
    $gpuClk = (& $adb shell cat /sys/class/kgsl/kgsl-3d0/clock_mhz 2>$null).Trim()
    $gpuBusy = (& $adb shell cat /sys/class/kgsl/kgsl-3d0/gpu_busy_percentage 2>$null).Trim()
    [PSCustomObject]@{
        Wake = ($power -match 'mWakefulness=Awake')
        SensorLocked = ($null -ne $sensorLock)
        GuardianDialog = ($null -ne $guardianDlg)
        Running = ($proc.Trim().Length -gt 0)
        GpuClockMhz = $gpuClk
        GpuBusy = $gpuBusy
    }
}

function Get-LatestLogPath {
    $dir = (& $adb shell "ls -td $remoteRoot/Logs/base_* 2>/dev/null | head -n 1").Trim()
    if (-not $dir) { return $null }
    return "$dir/console.log"
}

function Ensure-BackupConfig {
    & $adb shell "if [ ! -f $remoteRoot/Config.toml.bak ] && [ -f $remoteRoot/Config.toml ]; then cp $remoteRoot/Config.toml $remoteRoot/Config.toml.bak; fi" | Out-Null
}

function Restore-Config {
    & $adb shell "if [ -f $remoteRoot/Config.toml.bak ]; then cp $remoteRoot/Config.toml.bak $remoteRoot/Config.toml && rm -f $remoteRoot/Config.toml.bak && echo RESTORED; else echo NO_BACKUP; fi"
}

function Push-SoloConfig {
    Ensure-BackupConfig
    $tmp = [System.IO.Path]::GetTempFileName()
    @'
[paths]
dvd_root = "DATA"

[video]
graphics_api = "vulkan"
gx_thread = true
gx_overlap_frames = true
deindex_vertices = true
geometry_cache_mb = 32
native_vertex_input = true
widescreen = true
force_aspect = true

[vr]
world_units_per_meter = 1.0
hud_virtual_screen = true
hud_distance_meters = 2.0
hud_width_meters = 2.5
frame_interpolation_fps = 0
object_culling = false
controller_mode = "gamepad"
hand_tracking = false
render_scale = 0.85
antialiasing = false
foveation = "medium"
refresh_rate = 72
performance_level = "boost"

[netplay]
role = "off"
show_lobby = false
auto_connect = false

[diagnostics]
openxr_logging = true
wsr_shape_census = false
'@ | Set-Content -Path $tmp -Encoding ascii
    & $adb push $tmp "$remoteRoot/Config.toml" | Out-Null
    Remove-Item -Force $tmp
}

function Assert-Unlocked([object]$state) {
    if ($state.SensorLocked) {
        Write-Host 'BLOCKED: Quest SensorLockActivity is active ("Presiona el boton de encendido para activar las camaras y los microfonos").' -ForegroundColor Yellow
        Write-Host 'Press the physical power button on the Quest 3S once, then re-run this command.' -ForegroundColor Yellow
        exit 2
    }
    if ($state.GuardianDialog) {
        Write-Host 'BLOCKED: Quest GuardianDialogActivity is showing (boundary/Guardian confirmation needed in headset).' -ForegroundColor Yellow
        Write-Host 'Put on the headset or confirm the boundary dialog once, then re-run this command.' -ForegroundColor Yellow
        exit 3
    }
}

function Send-InjectButton([string]$btn) {
    $seq = [int](Get-Date -UFormat %s) % 100000
    & $adb shell "setprop debug.wiicompiled.inject ${seq}:${btn}" | Out-Null
    Write-Host "Injected ${seq}:${btn}"
}

function Set-Pose6Dof([string]$spec) {
    & $adb shell "setprop debug.wiicompiled.pose6dof $spec" | Out-Null
}

function Parse-Last6Dof([string]$logPath) {
    $line = (& $adb shell "grep '\[vr-6dof\]' '$logPath' 2>/dev/null | tail -n 1")
    if (-not $line) { return $null }
    if ($line -match 'scene=(-?\d+)\s+upm=([-\d\.]+)\s+head=\(([-\d\.]+),([-\d\.]+),([-\d\.]+)\)\s+fwd=\(([-\d\.]+),([-\d\.]+),([-\d\.]+)\)\s+rhand=\(([-\d\.]+),([-\d\.]+),([-\d\.]+)\)\s+lhand=\(([-\d\.]+),([-\d\.]+),([-\d\.]+)\)\s+tracked=(\d+)\s+finite=(\d+)\s+floor_m=([-\d\.]+)') {
        return [PSCustomObject]@{
            Scene = [int]$matches[1]; Upm = [double]$matches[2]
            Hx = [double]$matches[3]; Hy = [double]$matches[4]; Hz = [double]$matches[5]
            Fx = [double]$matches[6]; Fy = [double]$matches[7]; Fz = [double]$matches[8]
            Rx = [double]$matches[9]; Ry = [double]$matches[10]; Rz = [double]$matches[11]
            Finite = ([int]$matches[16] -eq 1); FloorM = [double]$matches[17]
            Raw = $line.Trim()
        }
    }
    return $null
}

switch ($Action) {
    'status' {
        $st = Get-QuestState
        $st | Format-List
        $log = Get-LatestLogPath
        if ($log) { Write-Host "Latest log: $log" }
    }
    'wake' {
        & $adb shell 'input keyevent KEYCODE_WAKEUP; am broadcast -a com.oculus.vrpowermanager.prox_close' | Out-Null
        Start-Sleep -Seconds 2
        Get-QuestState | Format-List
    }
    'launch' {
        $st = Get-QuestState
        if (-not $st.Wake) {
            & $adb shell 'input keyevent KEYCODE_WAKEUP; am broadcast -a com.oculus.vrpowermanager.prox_close' | Out-Null
            Start-Sleep -Seconds 2
            $st = Get-QuestState
        }
        Assert-Unlocked $st
        if ($Solo) { Push-SoloConfig }
        & $adb shell "am force-stop $package; setprop debug.wiicompiled.fpslog 1; setprop debug.wiicompiled.pose6dof off; am start -n $activity"
        Start-Sleep -Seconds 4
        Get-QuestState | Format-List
    }
    'stop' {
        & $adb shell "am force-stop $package"
    }
    'capture' {
        & $adb shell screencap -p /data/local/tmp/quest_auto.png
        & $adb pull /data/local/tmp/quest_auto.png $Out
        & $adb shell rm -f /data/local/tmp/quest_auto.png
        Write-Host "Saved $Out ($((Get-Item $Out).Length) bytes)"
    }
    'inject' {
        Send-InjectButton $Button
    }
    'profile' {
        $log = Get-LatestLogPath
        if (-not $log) { throw 'No Quest console.log found.' }
        Write-Host "Profiling $log for ${Seconds}s..."
        $gpuSamples = @()
        for ($i = 0; $i -lt [Math]::Max(1, $Seconds); $i++) {
            $busy = (& $adb shell cat /sys/class/kgsl/kgsl-3d0/gpu_busy_percentage 2>$null).Trim()
            $clk = (& $adb shell cat /sys/class/kgsl/kgsl-3d0/clock_mhz 2>$null).Trim()
            $gpuSamples += "$clk MHz / $busy"
            Start-Sleep -Seconds 1
        }
        Write-Host '=== GPU samples ==='
        $gpuSamples | Select-Object -Last 10
        Write-Host '=== Aurora / GX / XR profile ==='
        $localLog = [System.IO.Path]::GetTempFileName()
        & $adb pull $log $localLog | Out-Null
        Select-String -Path $localLog -Pattern 'Game frame rate|Draws a frame|Geometry cache|Frame staging|GPU timing|\[encode-steps\]|\[vr-worker\]|\[gx\] drawdone|guest-pace|view geometry|\[vr-6dof\]|png player eye height' |
            Select-Object -Last 35 | ForEach-Object { $_.Line }
        Remove-Item -Force $localLog
    }
    'verify6dof' {
        $st = Get-QuestState
        Assert-Unlocked $st
        $log = Get-LatestLogPath
        if (-not $log) { throw 'No Quest console.log found. Run -Action launch first.' }
        $seq = [int](Get-Date -UFormat %s) % 100000
        # Establish baseline (two calls ensure first_read latch clears).
        Set-Pose6Dof "${seq}:0,0,0,0,0,0,0,0,0"
        Start-Sleep -Milliseconds 900
        $seq++
        Set-Pose6Dof "${seq}:0,0,0,0,0,0,0,0,0"
        Start-Sleep -Milliseconds 1200
        $base = Parse-Last6Dof $log
        if (-not $base) {
            Write-Host 'FAIL: No [vr-6dof] line yet (ensure headset is inside an immersive sport scene with fpslog=1).' -ForegroundColor Red
            exit 1
        }
        Write-Host "Baseline: $($base.Raw)"

        # Sweep 1: head translation (+0.25, +0.15, -0.25 m)
        $seq++
        Set-Pose6Dof "${seq}:0.25,0.15,-0.25,0,0,0,0,0,0"
        Start-Sleep -Milliseconds 1200
        $t = Parse-Last6Dof $log

        # Sweep 2: head rotation (yaw +25 deg, pitch +15 deg)
        $seq++
        Set-Pose6Dof "${seq}:0,0,0,25,15,0,0,0,0"
        Start-Sleep -Milliseconds 1200
        $r = Parse-Last6Dof $log

        # Sweep 3: right controller offset (+0.20, +0.15, -0.25 m)
        $seq++
        Set-Pose6Dof "${seq}:0,0,0,0,0,0,0.20,0.15,-0.25"
        Start-Sleep -Milliseconds 1200
        $h = Parse-Last6Dof $log

        Set-Pose6Dof 'off'

        $dTrans = [Math]::Sqrt([Math]::Pow($t.Hx - $base.Hx, 2) + [Math]::Pow($t.Hy - $base.Hy, 2) + [Math]::Pow($t.Hz - $base.Hz, 2))
        $dFwd = [Math]::Sqrt([Math]::Pow($r.Fx - $base.Fx, 2) + [Math]::Pow($r.Fy - $base.Fy, 2) + [Math]::Pow($r.Fz - $base.Fz, 2))
        $dHand = [Math]::Sqrt([Math]::Pow($h.Rx - $base.Rx, 2) + [Math]::Pow($h.Ry - $base.Ry, 2) + [Math]::Pow($h.Rz - $base.Rz, 2))

        $checks = @(
            [PSCustomObject]@{ Check = 'Finite poses'; Value = "$($base.Finite -and $t.Finite -and $r.Finite -and $h.Finite)"; Pass = ($base.Finite -and $t.Finite -and $r.Finite -and $h.Finite) },
            [PSCustomObject]@{ Check = 'Head translation (expected ~0.384m)'; Value = ('{0:N3} m' -f $dTrans); Pass = ($dTrans -gt 0.30 -and $dTrans -lt 0.48) },
            [PSCustomObject]@{ Check = 'Head rotation fwd delta (expected >0.35)'; Value = ('{0:N3}' -f $dFwd); Pass = ($dFwd -gt 0.30) },
            [PSCustomObject]@{ Check = 'Right hand offset (expected ~0.354m)'; Value = ('{0:N3} m' -f $dHand); Pass = ($dHand -gt 0.28 -and $dHand -lt 0.44) }
        )
        $checks | Format-Table -AutoSize
        $localLog = [System.IO.Path]::GetTempFileName()
        & $adb pull $log $localLog | Out-Null
        Select-String -Path $localLog -Pattern 'view geometry:|png player eye height|png racket cal locked' | Select-Object -Last 6 | ForEach-Object { $_.Line }
        Remove-Item -Force $localLog
    }
    'restore' {
        Restore-Config
        & $adb shell 'setprop debug.wiicompiled.pose6dof off; setprop debug.wiicompiled.pointer off; setprop debug.wiicompiled.inject 0:none; setprop debug.wiicompiled.wiimotelog 0' | Out-Null
    }
    'sleep' {
        & $adb shell 'setprop debug.wiicompiled.pose6dof off; setprop debug.wiicompiled.pointer off; setprop debug.wiicompiled.inject 0:none; setprop debug.wiicompiled.wiimotelog 0; setprop debug.wiicompiled.fpslog 0; am force-stop org.viisports.quest; am broadcast -a com.oculus.vrpowermanager.automation_disable' | Out-Null
    }
}
