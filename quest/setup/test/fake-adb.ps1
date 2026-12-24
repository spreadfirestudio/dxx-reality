# A pretend adb and headset for testing setup.ps1 on a Windows runner
# (quest/setup/test/run-tests.ps1). fake-adb.exe (compiled by the tests)
# writes its arguments to a file, one per line in base64, and runs this with
# that file's path.
#
# The headset's storage is a folder: $env:FAKEADB_HOME\device\<path>. Its
# state (installed apps, the running app, folders the app made) is in
# $env:FAKEADB_HOME\state.json. $env:FAKEADB_SCENARIO picks what goes wrong:
#   normal         nothing
#   unauthorized   the first three device lists show the headset waiting
#   incompatible   another copy of the app, signed differently, is installed
#   shellmkdir     the first start of the app does nothing (the headset
#                  asleep), and a folder the shell makes for the app can't
#                  be used by it
#   rotatedlog     launches.log already long, and trimmed as the app does
#   logfail        launches.log can't be read
#   foreigndir     the app's folder already there, made by something else,
#                  so the app can't use it
#   asidefail      descent.pig can't be renamed to descent.pig.old
#   restorefail    descent.pig.part can't be renamed to descent.pig, nor
#                  descent.pig.old back to descent.pig
#   phone          a phone is connected too (nothing may be sent to it)
#   pushfail       the first push of a file arrives cut short
#   shotlistfail   the screenshots' folder can't be listed
#   shotcorrupt    screenshots arrive the same size but changed
#   shotrmfail     deleting screenshots does nothing (and says nothing)
#   blindapp       the app finds no game files, whatever is there (it
#                  shows its welcome, offering the shareware)

param([string]$ArgsFile)

$ErrorActionPreference = 'Stop'
$utf8 = New-Object System.Text.UTF8Encoding($false)
$stdout = New-Object System.IO.StreamWriter([Console]::OpenStandardOutput(), $utf8)
$stdout.AutoFlush = $true
$stderr = New-Object System.IO.StreamWriter([Console]::OpenStandardError(), $utf8)
$stderr.AutoFlush = $true

$argv = @()
foreach ($line in [IO.File]::ReadAllLines($ArgsFile)) {
    if ($line.Trim()) { $argv += [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($line.Trim())) }
}

$home_ = $env:FAKEADB_HOME
$scenario = $env:FAKEADB_SCENARIO
if (-not $scenario) { $scenario = 'normal' }
$deviceRoot = Join-Path $home_ 'device'
$stateFile = Join-Path $home_ 'state.json'
New-Item -ItemType Directory -Path $deviceRoot -Force | Out-Null
Add-Content -LiteralPath (Join-Path $home_ 'calls.log') -Value ($argv -join ' | ')

$state = $null
if (Test-Path -LiteralPath $stateFile) { $state = Get-Content -LiteralPath $stateFile -Raw | ConvertFrom-Json }
if (-not $state) {
    $state = New-Object psobject -Property @{ packages = @(); running = ''; appDirs = @(); deviceLists = 0; amStarts = 0; launches = 0; pushes = 0 }
    if ($scenario -eq 'incompatible') {
        $state.packages = @(New-Object psobject -Property @{ name = 'io.github.spreadfirestudio.dxxreality'; versionName = '0.9'; versionCode = 1; signer = 'other' })
    }
}
function Save-State { $state | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $stateFile -Encoding UTF8 }

function Out([string]$text) { $stdout.Write($text) }
function Err([string]$text) { $stderr.Write($text) }
function Finish([int]$code) { Save-State; $stdout.Flush(); $stderr.Flush(); exit $code }

function Local([string]$devicePath) {
    $p = $devicePath.Trim().Trim("'").Trim('"')
    return Join-Path $deviceRoot ($p.TrimStart('/') -replace '/', '\')
}

$AppUid = 10123
function Get-Package([string]$name) {
    foreach ($p in @($state.packages)) { if ($p.name -eq $name) { return $p } }
    return $null
}

function Install-Apk([string]$apk) {
    $info = @{ versionName = '1.0.0'; versionCode = 2; package = 'io.github.spreadfirestudio.dxxreality' }
    $appTxt = Join-Path (Split-Path -Parent $apk) 'app.txt'
    if (Test-Path -LiteralPath $appTxt) {
        foreach ($l in Get-Content -LiteralPath $appTxt) { if ($l -match '^(\w+)=(.*)$') { $info[$Matches[1]] = $Matches[2] } }
    }
    $existing = Get-Package $info.package
    if ($existing -and $existing.signer -eq 'other') {
        Out "Performing Streamed Install`r`n"
        Err "adb: failed to install $($apk): Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: Existing package $($info.package) signatures do not match newer version; ignoring!]`r`n"
        Finish 1
    }
    if ($existing -and [long]$existing.versionCode -gt [long]$info.versionCode) {
        Err "adb: failed to install $($apk): Failure [INSTALL_FAILED_VERSION_DOWNGRADE]`r`n"
        Finish 1
    }
    $md5 = (Get-FileHash -LiteralPath $apk -Algorithm MD5).Hash.ToLowerInvariant()
    $state.packages = @(@($state.packages) | Where-Object { $_.name -ne $info.package }) + @(New-Object psobject -Property @{ name = $info.package; versionName = $info.version; versionCode = [long]$info.versionCode; signer = 'release'; apkMd5 = $md5 })
    Out "Performing Streamed Install`r`nSuccess`r`n"
    Finish 0
}

function Start-App([string]$package) {
    if (-not (Get-Package $package)) { Err "Error: Activity class does not exist.`r`n"; Finish 1 }
    $state.amStarts = [int]$state.amStarts + 1
    if ($scenario -eq 'shellmkdir' -and [int]$state.amStarts -eq 1) {
        # The headset asleep: the first start does nothing.
        Out "Starting: Intent { cmp=$package/.DescentActivity }`r`n"
        Finish 0
    }
    $dirDevice = "/sdcard/Android/data/$package/files"
    $dir = Local $dirDevice
    if (-not (Test-Path -LiteralPath $dir)) {
        New-Item -ItemType Directory -Path $dir -Force | Out-Null
        $state.appDirs = @(@($state.appDirs) + $dirDevice)
    }
    $state.running = $package
    $usable = ($scenario -ne 'shellmkdir' -and $scenario -ne 'foreigndir') -or (@($state.appDirs) -contains $dirDevice)
    if ($usable) {
        $hog = Join-Path $dir 'descent.hog'
        $pig = Join-Path $dir 'descent.pig'
        $log = Join-Path $dir 'launches.log'
        if ($scenario -eq 'rotatedlog') {
            # A long log of old launches, so that this launch's lines make the
            # app trim it: the log then has fewer lines than before.
            $have = 0
            if (Test-Path -LiteralPath $log) { $have = (Get-Item -LiteralPath $log).Length }
            $old = New-Object System.Text.StringBuilder
            $k = 0
            while ($have + $old.Length -lt 32700) {
                $k++
                [void]$old.Append(("2026-12-01 10:{0:D2}:00 launch: 0.1.{1}-abcdef0, a fresh process ({2})`r`n" -f ($k % 60), $k, (1000 + $k)))
            }
            if ($old.Length) { [IO.File]::AppendAllText($log, $old.ToString()) }
        }
        $state.launches = [int]$state.launches + 1
        $stamp = '2026-12-15 10:{0:D2}:{1:D2} ' -f [int]($state.launches / 60), ($state.launches % 60)
        $lines = @()
        # (Build 159) As the 1.0 app (DescentActivity): with neither game
        # file, the shareware if it was downloaded (shareware/), else the
        # welcome offering it; with one of them, the message naming the
        # other, and no shareware. In blindapp the app sees no game files.
        $haveHog = Test-Path -LiteralPath $hog
        $havePig = Test-Path -LiteralPath $pig
        if ($scenario -eq 'blindapp') { $haveHog = $false; $havePig = $false }
        $shareware = (Test-Path -LiteralPath (Join-Path $dir 'shareware\descent.hog')) -and (Test-Path -LiteralPath (Join-Path $dir 'shareware\descent.pig'))
        if (-not $haveHog -and -not $havePig -and $shareware -and $scenario -ne 'blindapp') {
            $lines += $stamp + ('launch: 1.0.0, a fresh process ({0}), the free shareware' -f (4000 + $state.launches))
            $lines += $stamp + 'game: started; setting up VR'
            $lines += $stamp + 'game: its first frame shown'
        } elseif (-not $haveHog -and -not $havePig) {
            $lines += $stamp + 'launch: game files: descent.hog and descent.pig are missing; the message shown (with the shareware offered), the game not started'
            $state.running = ''
        } elseif (-not $haveHog -or -not $havePig) {
            $gone = 'descent.pig'
            if (-not $haveHog) { $gone = 'descent.hog' }
            $lines += $stamp + ('launch: game files: {0} is missing; the message shown, the game not started' -f $gone)
            $state.running = ''
        } else {
            $lines += $stamp + ('launch: 1.0.0, a fresh process ({0})' -f (4000 + $state.launches))
            $lines += $stamp + 'game: started; setting up VR'
            $lines += $stamp + 'game: its first frame shown'
        }
        Add-Content -LiteralPath $log -Value $lines
        # The app keeps the log small: past 32 KB, the newer half.
        if ((Get-Item -LiteralPath $log).Length -gt 32768) {
            $text = [IO.File]::ReadAllText($log)
            $text = $text.Substring($text.Length - 16384)
            $text = $text.Substring($text.IndexOf("`n") + 1)
            [IO.File]::WriteAllText($log, $text)
        }
    }
    Out "Starting: Intent { cmp=$package/.DescentActivity }`r`n"
    Finish 0
}

function Run-Shell([string]$cmd) {
    $words = @([regex]::Matches($cmd, "'[^']*'|\S+") | ForEach-Object { $_.Value.Trim("'") })
    $verb = $words[0]
    switch ($verb) {
        'getprop' {
            switch ($words[1]) {
                'ro.product.model' { Out "Quest 3`r`n" }
                'ro.product.device' { Out "eureka`r`n" }
                default { Out "fake`r`n" }
            }
            Finish 0
        }
        'pm' {
            if ($words[1] -eq 'path') {
                $p = Get-Package $words[2]
                if ($p) { Out "package:/data/app/~~fake==/$($p.name)-1==/base.apk`r`n"; Finish 0 }
                Finish 1
            }
            if ($words[1] -eq 'list') {
                foreach ($p in @($state.packages)) { if ($p.name -like "*$($words[3])*") { Out "package:$($p.name)`r`n" } }
                Finish 0
            }
            if ($words[1] -eq 'install') { Install-Apk (Local $words[-1]) }
            Finish 1
        }
        'dumpsys' {
            $p = Get-Package $words[2]
            if ($p) { Out "Packages:`r`n  Package [$($p.name)]`r`n    userId=$AppUid`r`n    versionCode=$($p.versionCode) minSdk=29 targetSdk=32`r`n    versionName=$($p.versionName)`r`n" }
            Finish 0
        }
        'df' { Out "Filesystem     1K-blocks     Used Available Use% Mounted on`r`n/dev/fuse      110017688 47263296  62754392  43% /storage/emulated`r`n"; Finish 0 }
        'stat' {
            $f = Local $words[-1]
            if ($words[2] -eq '%u') {
                if (-not (Test-Path -LiteralPath $f)) { Err "stat: no such file`r`n"; Finish 1 }
                $devicePath = $words[-1].Trim("'")
                if (@($state.appDirs) -contains $devicePath) { Out "$AppUid`r`n" } else { Out "2000`r`n" }
                Finish 0
            }
            if (Test-Path -LiteralPath $f -PathType Leaf) { Out ("{0}`r`n" -f (Get-Item -LiteralPath $f).Length); Finish 0 }
            Err "stat: '$($words[-1])': No such file or directory`r`n"; Finish 1
        }
        'md5sum' {
            if ($words[-1] -like '/data/app/*') {
                $p = @($state.packages) | Where-Object { $words[-1] -like "*$($_.name)-1*" } | Select-Object -First 1
                if ($p -and $p.apkMd5) { Out ("{0}  {1}`r`n" -f $p.apkMd5, $words[-1]); Finish 0 }
                Finish 1
            }
            $f = Local $words[-1]
            if (Test-Path -LiteralPath $f -PathType Leaf) { Out ("{0}  {1}`r`n" -f (Get-FileHash -LiteralPath $f -Algorithm MD5).Hash.ToLowerInvariant(), $words[-1]); Finish 0 }
            Err "md5sum: $($words[-1]): No such file or directory`r`n"; Finish 1
        }
        'ls' {
            $f = Local $words[-1]
            $flags = (@($words | Select-Object -Skip 1 | Where-Object { $_ -like '-*' }) -join '')
            if ($scenario -eq 'shotlistfail' -and $words[-1] -like '*/screenshots') { Err "ls: $($words[-1]): Permission denied`r`n"; Finish 1 }
            if (-not (Test-Path -LiteralPath $f)) { Err "ls: $($words[-1]): No such file or directory`r`n"; Finish 1 }
            if ($flags -match 'd') { Out "$($words[-1])`r`n"; Finish 0 }
            if ($flags -match 'a') { if ($flags -match 'p') { Out "./`r`n../`r`n" } else { Out ".`r`n..`r`n" } }
            foreach ($i in Get-ChildItem -LiteralPath $f -Force) {
                $n = $i.Name
                if ($i.PSIsContainer -and $flags -match 'p') { $n += '/' }
                if ($flags -match 'l') { Out ("-rw-rw---- 1 u0_a123 ext_data_rw {0} 2026-12-15 10:00 {1}`r`n" -f $i.Length, $n) } else { Out "$n`r`n" }
            }
            Finish 0
        }
        'rmdir' {
            $f = Local $words[-1]
            if (-not (Test-Path -LiteralPath $f -PathType Container)) { Err "rmdir: '$($words[-1])': No such file or directory`r`n"; Finish 1 }
            if (@(Get-ChildItem -LiteralPath $f -Force).Count -gt 0) { Err "rmdir: '$($words[-1])': Directory not empty`r`n"; Finish 1 }
            Remove-Item -LiteralPath $f -Force
            $state.appDirs = @(@($state.appDirs) | Where-Object { $_ -ne $words[-1] })
            Finish 0
        }
        'mkdir' { New-Item -ItemType Directory -Path (Local $words[-1]) -Force | Out-Null; Finish 0 }
        'cp' { Copy-Item -LiteralPath (Local $words[1]) -Destination (Local $words[2]) -Force; Finish 0 }
        'mv' {
            $a2 = @($words | Where-Object { $_ -ne '-f' })
            $fail = ($scenario -eq 'asidefail' -and $a2[1] -like '*/descent.pig' -and $a2[2] -like '*/descent.pig.old') -or
                    ($scenario -eq 'restorefail' -and $a2[2] -like '*/descent.pig' -and ($a2[1] -like '*/descent.pig.part' -or $a2[1] -like '*/descent.pig.old'))
            if ($fail) { Err "mv: rename '$($a2[1])': I/O error`r`n"; Finish 1 }
            $src = Local $a2[1]
            if (-not (Test-Path -LiteralPath $src)) { Err "mv: $($a2[1]): No such file or directory`r`n"; Finish 1 }
            Move-Item -LiteralPath $src -Destination (Local $a2[2]) -Force
            Finish 0
        }
        'rm' {
            # Every name given (rm -f a b).
            foreach ($target in @($words | Select-Object -Skip 1 | Where-Object { $_ -notlike '-*' })) {
                if ($scenario -eq 'shotrmfail' -and $target -like '*/screenshots/*') { continue }
                $f = Local $target
                if (Test-Path -LiteralPath $f) { Remove-Item -LiteralPath $f -Recurse -Force }
                $state.appDirs = @(@($state.appDirs) | Where-Object { -not $_.StartsWith($target) })
            }
            Finish 0
        }
        'cat' {
            if ($scenario -eq 'logfail' -and $words[-1] -like '*launches.log') { Err "cat: $($words[-1]): Permission denied`r`n"; Finish 1 }
            $f = Local $words[-1]
            if (Test-Path -LiteralPath $f -PathType Leaf) { Out ([IO.File]::ReadAllText($f)); Finish 0 }
            Err "cat: $($words[-1]): No such file or directory`r`n"; Finish 1
        }
        'am' {
            if ($words[1] -eq 'start') { Start-App (($words[-1] -split '/')[0]) }
            if ($words[1] -eq 'force-stop') { $state.running = ''; Finish 0 }
            Finish 0
        }
        'pidof' { if ($state.running -eq $words[1]) { Out "4242`r`n"; Finish 0 } ; Finish 1 }
        'input' { Finish 0 }
        default { Err "/system/bin/sh: $($verb): inaccessible or not found`r`n"; Finish 127 }
    }
}

# --- The command ---
$a = @($argv)
if ($a.Count -ge 2 -and $a[0] -eq '-s') {
    if ($a[1] -ne 'FAKE123') { Err "adb: device '$($a[1])' not found`r`n"; Finish 1 }
    $a = @($a[2..($a.Count - 1)])
}
switch ($a[0]) {
    'version' { Out "Android Debug Bridge version 1.0.41`r`nVersion 35.0.2-fake`r`nInstalled as fake`r`n"; Finish 0 }
    'start-server' { Finish 0 }
    'kill-server' { Finish 0 }
    'reconnect' { Finish 0 }
    'devices' {
        $state.deviceLists = [int]$state.deviceLists + 1
        Out "List of devices attached`r`n"
        if ($scenario -eq 'phone') { Out "PHONE123               device usb:1-2 product:sunfish model:Pixel_4a device:sunfish transport_id:2`r`n" }
        if ($scenario -eq 'unauthorized' -and [int]$state.deviceLists -le 3) {
            Out "FAKE123                unauthorized usb:1-1 transport_id:1`r`n`r`n"
        } else {
            Out "FAKE123                device usb:1-1 product:eureka model:Quest_3 device:eureka transport_id:1`r`n`r`n"
        }
        Finish 0
    }
    'install' { Install-Apk $a[-1] }
    'uninstall' {
        $state.packages = @(@($state.packages) | Where-Object { $_.name -ne $a[1] })
        $dir = Local "/sdcard/Android/data/$($a[1])"
        if (Test-Path -LiteralPath $dir) { Remove-Item -LiteralPath $dir -Recurse -Force }
        $state.appDirs = @()
        Out "Success`r`n"; Finish 0
    }
    'push' {
        $src = $a[1]; $dst = Local $a[2]
        if (-not (Test-Path -LiteralPath $src)) { Err "adb: error: cannot stat '$src': No such file or directory`r`n"; Finish 1 }
        New-Item -ItemType Directory -Path (Split-Path -Parent $dst) -Force | Out-Null
        $state.pushes = [int]$state.pushes + 1
        if ($scenario -eq 'pushfail' -and [int]$state.pushes -eq 1) {
            # Cut short: half the file arrives.
            $bytes = [IO.File]::ReadAllBytes($src)
            [IO.File]::WriteAllBytes($dst, $bytes[0..([int]($bytes.Length / 2))])
            Err "adb: error: failed to copy '$src': connection reset`r`n"
            Finish 1
        }
        Copy-Item -LiteralPath $src -Destination $dst -Force
        Out ("{0}: 1 file pushed, 0 skipped. 40.0 MB/s ({1} bytes in 0.100s)`r`n" -f $src, (Get-Item -LiteralPath $src).Length)
        Finish 0
    }
    'pull' {
        $src = Local $a[1]; $dst = $a[2]
        if (-not (Test-Path -LiteralPath $src)) { Err "adb: error: failed to stat remote object '$($a[1])': No such file or directory`r`n"; Finish 1 }
        Copy-Item -LiteralPath $src -Destination $dst -Recurse -Force
        if ($scenario -eq 'shotcorrupt' -and $a[1] -like '*/screenshots/*') {
            # Arrives the same size, one byte changed.
            $bytes = [IO.File]::ReadAllBytes($dst)
            $bytes[0] = $bytes[0] -bxor 0xFF
            [IO.File]::WriteAllBytes($dst, $bytes)
        }
        Out "$($a[1]): 1 file pulled, 0 skipped.`r`n"; Finish 0
    }
    'logcat' {
        Out "12-15 10:00:00.000   900   950 I ActivityManager: Start proc 4242:io.github.spreadfirestudio.dxxreality/u0a123 for top-activity`r`n"
        Out "12-15 10:00:00.100  4242  4260 I DescentQuest: DXX-Reality 1.0.0, ours, device FAKE123`r`n"
        Out "12-15 10:00:00.200   100   100 I Other   : not ours, serial FAKE123`r`n"
        Out "12-15 10:00:00.250  5555  5555 I SDL     : another app's SDL, not ours`r`n"
        Out "12-15 10:00:00.260  5555  5555 I Other   : more of another app, not ours`r`n"
        Out "12-15 10:00:00.300  4242  4261 I SDL     : SDL started, ours`r`n"
        # The same error 30 times (a game writing it every frame as it ends):
        # kept 20 times, with a count of the rest.
        for ($i = 0; $i -lt 30; $i++) { Out ("12-15 10:00:00.{0:d3}  4242  4262 E DescentQuest: dqgl: shader compile failed: eady ((null))`r`n" -f (400 + $i)) }
        Out "12-15 10:00:01.000   900   950 I ActivityManager: Process io.github.spreadfirestudio.dxxreality (pid 4242) has died: fg TOP`r`n"
        Out "12-15 10:00:02.000  4242  4242 I Other   : the number used again, not ours`r`n"
        Out "12-15 10:00:03.000   900   950 I ActivityManager: Start proc 4300:io.github.spreadfirestudio.dxxreality.test/u0a124 for top-activity`r`n"
        Out "12-15 10:00:03.100  4300  4300 I DescentQuest: the test build, not ours`r`n"
        Finish 0
    }
    'shell' { Run-Shell (($a[1..($a.Count - 1)]) -join ' ') }
    default { Err "adb: unknown command $($a[0])`r`n"; Finish 1 }
}
Finish 0
