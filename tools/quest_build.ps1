# ViiSports for Meta Quest standalone: build the debug APK, install it, push the game data, launch,
# and pull logs. Output: build\logs\quest_build.log (last line "QUEST_BUILD_DONE exit=<n>").
#
#   powershell -ExecutionPolicy Bypass -File tools\quest_build.ps1                 # build the APK only
#   powershell -ExecutionPolicy Bypass -File tools\quest_build.ps1 -Install        # + adb install
#   powershell -ExecutionPolicy Bypass -File tools\quest_build.ps1 -PushData       # disc, NAND, Config.toml (once)
#   powershell -ExecutionPolicy Bypass -File tools\quest_build.ps1 -NoBuild -Launch
#   powershell -ExecutionPolicy Bypass -File tools\quest_build.ps1 -NoBuild -PullLogs
#
# Prerequisites: tools\build_dawn_quest.ps1 (patched Dawn in tools\dawn-quest), Android SDK with NDK
# 29.0.14206865 and CMake 4.1.2, a JDK 17-21 (Android Studio's JBR), the SDL3 AAR in
# src\android\app\libs, the translated game in build\generated (translate-recursive), and the two font
# files in build\out. The PC build itself is not needed.
[CmdletBinding()]
param(
    [switch]$NoBuild,
    [int]$Jobs = 8,
    [switch]$Install,
    [switch]$PushData,
    [switch]$ForceData,
    [switch]$Launch,
    [switch]$PullLogs
)
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$log = Join-Path $root 'build\logs\quest_build.log'
New-Item -ItemType Directory -Force (Split-Path $log) | Out-Null
"QUEST_BUILD_START $(Get-Date -Format o)" | Out-File $log -Encoding utf8
function Log($m) { $m | Out-File $log -Append -Encoding utf8; Write-Host $m }

$package = 'org.viisports.quest'
$remoteRoot = "/sdcard/Android/data/$package/files/ViiSportsResort"
$sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
$adb = Join-Path $sdk 'platform-tools\adb.exe'
$apk = Join-Path $root 'src\android\app\build\outputs\apk\debug\app-debug.apk'
$code = 0
try {
    if (-not $NoBuild) {
        # Gradle 8.13 / AGP 8.13 need a JDK 17-21; the default JDK on this PC is 24.
        # Prefer known JDK 17-21 installs: the user's JAVA_HOME points at JDK 25 (Ghidra),
        # which Gradle 8.13 cannot run on.
        $jdkCandidates = @("$env:ProgramFiles\Android\Android Studio\jbr", "$env:ProgramFiles\Android\Android Studio1\jbr")
        $jdkCandidates += @(Get-ChildItem "$env:ProgramFiles\Microsoft\jdk-21*", "$env:ProgramFiles\Eclipse Adoptium\jdk-21*" -Directory -ErrorAction SilentlyContinue | ForEach-Object FullName)
        if ($env:JAVA_HOME -and (Test-Path (Join-Path $env:JAVA_HOME 'bin\java.exe'))) { $jdkCandidates += @($env:JAVA_HOME) }
        $jbr = $jdkCandidates | Where-Object { $_ -and (Test-Path (Join-Path $_ 'bin\java.exe')) } | Select-Object -First 1
        if (-not $jbr) { $code = 2; throw 'No JDK 21 found (Android Studio JBR, JAVA_HOME, or Program Files Microsoft/Eclipse Adoptium jdk-21*)' }
        $env:JAVA_HOME = $jbr
        $env:ANDROID_HOME = $sdk
        $sdkDir = $sdk.Replace('\', '\\').Replace(':', '\:')
        "sdk.dir=$sdkDir" | Out-File (Join-Path $root 'src\android\local.properties') -Encoding ascii

        # The game stops at its first text without them.
        foreach ($font in 'font_western.bin', 'font_japanese.bin') {
            if (-not (Test-Path "$root\build\out\$font")) { $code = 3; throw "build\out\$font is missing" }
        }

        $translator = "$root\src\translator\src\Translator.Cli\bin\Release\net8.0\Translator.Cli.exe"
        Log '== generate-data-init'
        & $translator generate-data-init --project projects/wsr/recomp.yml *>&1 | Select-Object -Last 5 | ForEach-Object { Log $_ }
        if ($LASTEXITCODE -ne 0) { $code = 11; throw "generate-data-init failed ($LASTEXITCODE)" }

        Log '== emit-build-shards'
        & $translator emit-build-shards --project projects/wsr/recomp.yml --base-metadata build/generated/base_translation_output.json --base-functions-dir build/generated/functions --native-source-dir src/runtime/src --out build/generated/build_shards *>&1 | Select-Object -Last 5 | ForEach-Object { Log $_ }
        if ($LASTEXITCODE -ne 0) { $code = 10; throw "emit-build-shards failed ($LASTEXITCODE)" }

        Log '== gradle assembleDebug'
        Push-Location (Join-Path $root 'src\android')
        & .\gradlew.bat assembleDebug "-PvsJobs=$Jobs" --console=plain *>&1 | Out-File "$root\build\logs\quest_gradle.log" -Encoding utf8
        $gradleExit = $LASTEXITCODE
        Pop-Location
        Get-Content "$root\build\logs\quest_gradle.log" | Select-String -Pattern 'error:|FAILED|FAILURE|What went wrong' | Select-Object -First 40 | ForEach-Object { Log $_.Line }
        Get-Content "$root\build\logs\quest_gradle.log" -Tail 5 | ForEach-Object { Log $_ }
        if ($gradleExit -ne 0) { $code = 20; throw "gradle failed ($gradleExit)" }
        Log ('APK=' + $apk + ' SIZE=' + (Get-Item $apk).Length)
    }

    if ($Install -or $PushData -or $Launch -or $PullLogs) {
        $devices = (& $adb devices) | Select-Object -Skip 1 | Where-Object { $_ -match '\tdevice$' }
        if (-not $devices) { $code = 40; throw 'No headset over adb (USB debugging on, and allowed in the headset?)' }
        # One headset can be listed several times, over USB and Wi-Fi (its address then has a colon). USB first.
        $device = $devices | Sort-Object { $_ -match ':' } | Select-Object -First 1
        $env:ANDROID_SERIAL = ($device -split '\t')[0]
        Log ("DEVICE=" + $env:ANDROID_SERIAL + " MODEL=" + (& $adb shell getprop ro.product.model))
    }

    if ($Install) {
        Log '== adb install'
        & $adb install -r -g $apk *>&1 | ForEach-Object { Log $_ }
        if ($LASTEXITCODE -ne 0) { $code = 41; throw 'adb install failed' }
    }

    if ($PushData) {
        Log '== push data'
        # The app must create its own files/ directory first (a directory adb creates belongs to the
        # shell user): start it once if it has never run.
        $hasRoot = (& $adb shell "test -d $remoteRoot && echo yes") -eq 'yes'
        if (-not $hasRoot) {
            & $adb shell am start -n "$package/.QuestActivity" | Out-Null
            Start-Sleep 6
            & $adb shell am force-stop $package | Out-Null
        }
        # Directory pushes fail on the Quest 3 after the first file ("failed to read copy response:
        # EOF", with or without -z none; single files are fine), so folders travel as one tar each
        # and toybox tar unpacks them on the headset.
        $tars = Join-Path $root 'build\quest-deps'
        New-Item -ItemType Directory -Force $tars | Out-Null
        $hasDisc = (& $adb shell "test -f $remoteRoot/DATA/sys/main.dol && echo yes") -eq 'yes'
        if ($ForceData -or -not $hasDisc) {
            Log 'pushing build\extracted -> DATA (about 850 MB as data.tar)'
            tar.exe -cf "$tars\data.tar" -C "$root\build\extracted" .
            & $adb push "$tars\data.tar" "$remoteRoot/data.tar" *>&1 | Select-Object -Last 1 | ForEach-Object { Log $_ }
            if ($LASTEXITCODE -ne 0) { $code = 42; throw 'pushing the disc failed' }
            & $adb shell "cd $remoteRoot && rm -rf DATA && mkdir DATA && tar -xf data.tar -C DATA && rm data.tar && du -sh DATA" *>&1 | ForEach-Object { Log $_ }
        } else {
            Log 'DATA already on the headset (use -ForceData to replace it)'
        }
        $hasNand = (& $adb shell "test -d $remoteRoot/NAND && echo yes") -eq 'yes'
        if (-not (Test-Path "$root\build\out\UserData\NAND")) {
            Log 'No PC saves to copy: the game makes its own on the headset'
        } elseif ($ForceData -or -not $hasNand) {
            tar.exe -cf "$tars\nand.tar" -C "$root\build\out\UserData" NAND
            & $adb push "$tars\nand.tar" "$remoteRoot/nand.tar" *>&1 | Select-Object -Last 1 | ForEach-Object { Log $_ }
            # The game writes saves here, so make the shell-owned tree writable for the app.
            & $adb shell "cd $remoteRoot && rm -rf NAND && tar -xf nand.tar && rm nand.tar && chmod -R a+rwX NAND" *>&1 | ForEach-Object { Log $_ }
        } else {
            Log 'NAND already on the headset (saves kept; use -ForceData to replace with the PC copy)'
        }
        & $adb push "$root\tools\quest_config.toml" "$remoteRoot/Config.toml" *>&1 | Select-Object -Last 1 | ForEach-Object { Log $_ }
        & $adb shell chmod 666 "$remoteRoot/Config.toml" | Out-Null
    }

    if ($Launch) {
        Log '== launch'
        & $adb shell am force-stop $package | Out-Null
        & $adb shell am start -n "$package/.QuestActivity" *>&1 | ForEach-Object { Log $_ }
    }

    if ($PullLogs) {
        Log '== pull logs'
        $newest = (& $adb shell "ls -t $remoteRoot/Logs | head -1").Trim()
        if (-not $newest) { $code = 43; throw 'No Logs on the headset yet' }
        $dest = Join-Path $root 'build\quest-logs'
        New-Item -ItemType Directory -Force $dest | Out-Null
        & $adb pull "$remoteRoot/Logs/$newest" "$dest" *>&1 | Select-Object -Last 1 | ForEach-Object { Log $_ }
        & $adb logcat -d -s SDL ViiSportsQuest ViiSportsResort DEBUG AndroidRuntime libc *>&1 | Out-File (Join-Path $dest "$newest.logcat.txt") -Encoding utf8
        Log ("QUEST_LOG=" + (Join-Path $dest "$newest\console.log"))
    }
} catch {
    Log "ERROR: $_"
    if ($code -eq 0) { $code = 1 }
}
Log "QUEST_BUILD_DONE exit=$code"
exit $code
