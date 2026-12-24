# DXX-Reality setup for Windows.
#
# Puts DXX-Reality on a Meta Quest headset connected to this PC by USB:
#   1. finds the player's own copy of Descent (descent.hog and descent.pig);
#   2. gets Google's connection tool (adb) from Google;
#   3. waits for the headset, with a plain message for each thing that can go
#      wrong;
#   4. installs the app (an update keeps the pilots and saved games);
#   5. copies the game files, and if the player wants them, DXX-Rebirth's
#      high-resolution pack and recorded music, checking their fingerprints;
#   6. checks every file arrived and, if the player wants, starts the game to
#      see that it runs.
# With -SaveLogs it instead gathers the game's logs from the headset into a
# zip on the Desktop, for a bug report; with -CopyScreenshots it copies the
# screenshots taken in the game (dev mode) to the PC's Pictures folder.
#
# Started by Setup.cmd, "Save logs for a bug report.cmd" and "Copy
# screenshots from the headset.cmd" with Windows
# PowerShell 5.1 (part of Windows 10 and 11). Nothing here needs
# administrator rights. Everything it keeps is in %LOCALAPPDATA%\DXX-Reality:
# Google's adb, downloaded packs, backups and its own logs.
#
# Plain ASCII on purpose: Windows PowerShell reads a script without a byte
# order mark in the PC's own code page.

[CmdletBinding()]
param(
    [switch]$SaveLogs,
    [switch]$CopyScreenshots,
    [switch]$FromLauncher,
    # The folder with descent.hog and descent.pig, skipping the search.
    [string]$GameDir,
    # For tests: every question takes its default answer, nothing waits for a
    # key, and the headset wait gives up after a minute.
    [switch]$Unattended,
    # For tests: this adb rather than Google's.
    [string]$AdbPath,
    # For tests: another folder for what setup keeps.
    [string]$WorkDir,
    # For tests: the optional packs are left out.
    [switch]$NoPacks,
    # For tests: every address the packs come from is one that can't be
    # reached, as if DXX-Rebirth's site and the Internet Archive were gone.
    [switch]$TestDeadPackSites,
    # For tests: answers yes to letting the game make its folder again
    # (unattended, the answer is otherwise no).
    [switch]$TestAllowRepair,
    # For tests (-CopyScreenshots): answers yes to deleting the copied
    # screenshots from the headset; and makes the last step of each copy
    # (moving it into place) fail.
    [switch]$TestDeleteShots,
    [switch]$TestFailMove
)

$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'   # Windows PowerShell's progress bar slows downloads badly

# --- What this setup installs ----------------------------------------------

$script:Here = $PSScriptRoot
if (-not $script:Here) { $script:Here = Split-Path -Parent $MyInvocation.MyCommand.Path }
$script:Top = Split-Path -Parent $script:Here

$script:App = @{ package = 'io.github.spreadfirestudio.dxxreality'; version = ''; versionCode = '0'; apk = '' }
$appInfo = Join-Path $script:Here 'app.txt'
if (Test-Path -LiteralPath $appInfo) {
    foreach ($line in (Get-Content -LiteralPath $appInfo)) {
        if ($line -match '^\s*([A-Za-z]+)\s*=\s*(.*?)\s*$') { $script:App[$Matches[1]] = $Matches[2] }
    }
}
if (-not $script:App.apk) {
    $first = Get-ChildItem -LiteralPath $script:Here -Filter '*.apk' -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($first) { $script:App.apk = $first.Name }
}
$script:Package = $script:App.package
$script:DevicePackageDir = "/sdcard/Android/data/$($script:Package)"
$script:DeviceDir = "$($script:DevicePackageDir)/files"
$script:Activity = "$($script:Package)/.DescentActivity"

$WebSite = 'dxx-reality.net'
$BugEmail = 'hello@dxx-reality.net'
$DriverPage = 'https://developers.meta.com/horizon/downloads/package/oculus-adb-drivers/'
# Google's connection tool: a known version, checked by its SHA-256; if that
# can't be had, Google's latest, used only if Windows confirms that Google
# signed adb.exe and its two libraries. No other adb is ever run unchecked.
$PlatformTools = @{
    url = 'https://dl.google.com/android/repository/platform-tools_r37.0.3-win.zip'
    sha256 = '89D108360A3BF2924D3BEA837239EDACCC22FD6FF5BEFD3787C4348A9FE4F09D'
    latest = 'https://dl.google.com/android/repository/platform-tools-latest-windows.zip'
}
$PlatformToolsUrl = $PlatformTools.url
$StoreLinks = @(
    'GOG:   https://www.gog.com/en/game/descent',
    'Steam: https://store.steampowered.com/app/273570/Descent/'
)

# Descent 1.5, the version sold today (GOG and Steam), and the free demo.
$KnownGame = @{
    full = @{ hog = '83D76FF0C46BB2E7348A49BDD287AD764ABEDA0D851BFB16B42C1EDE93B21052'; pig = '093F9CC029200E9D71D5E14F2F06E5E876A658DD64DC664D6911C5D24D7B64FE' }
    demo = @{ hog = '26D1E31E7709DFE6DDDF17CCD37F5C82E866DCE49A0FAF07E90BA3213B288EAB'; pig = 'B67865E513452A35887A20270D17FDFB5AF1A2EDAAAE247BC523489F1D84F9AC' }
}

# DXX-Rebirth's add-on packs, never bundled. DXX-Rebirth's site offers its
# Descent 1 add-ons as one zip (157 MB since 2023; the single files it once
# had are gone), from which setup keeps these two; if the site can't be
# reached, each comes from the Internet Archive's copy of the old single
# file. Each is checked against its fingerprint.
$RebirthAddons = @{ url = 'https://www.dxx-rebirth.com/d1x-rebirth_addons.zip'; size = 156800766 }
# Setup's note to the game of the packs added (Copy-GameFiles), one name a
# line: the game uses them from its next start, then deletes the note
# (dqvr.cpp, apply_extras_added).
$ExtrasNoteName = 'extras-added.txt'
$script:Packs = @(
    @{
        name = 'd1xr-hires.dxa'
        title = 'High-resolution menus and briefings'
        credit = 'by zico (DXX-Rebirth)'
        size = 1426884
        sha256 = 'B30A164FA9C6DFF05EDA6D50F777777DF843968D32053F5CC9453FE89D5BED19'
        md5 = '7d978ce3875995e54cbf426167e88b94'
        entries = @('font1-1h.fnt', 'descenth.pcx')
        urls = @(
            'https://web.archive.org/web/20230702124034id_/https://www.dxx-rebirth.com/download/dxx/res/d1xr-hires.dxa',
            'https://web.archive.org/web/20230702124034if_/https://www.dxx-rebirth.com/download/dxx/res/d1xr-hires.dxa'
        )
    },
    @{
        name = 'd1xr-sc55-music.dxa'
        title = 'The recorded soundtrack (Roland SC-55)'
        credit = 'pack by zico (DXX-Rebirth), recordings by Brandon Blume'
        size = 72803408
        sha256 = 'B27F7B9DC5F9C2744402C56C9499DFD9503C17E73A2A5223E745529D7867962F'
        md5 = 'bf54b45a648052b2531bbb95c001403b'
        entries = @('descent.sng', 'game01.ogg')
        urls = @(
            'https://web.archive.org/web/20221208193318id_/https://www.dxx-rebirth.com/download/dxx/res/d1xr-sc55-music.dxa',
            'https://web.archive.org/web/20221208193318if_/https://www.dxx-rebirth.com/download/dxx/res/d1xr-sc55-music.dxa'
        )
    }
)

if ($TestDeadPackSites) {
    $RebirthAddons.url = 'https://dxx-reality-setup-test.invalid/d1x-rebirth_addons.zip'
    foreach ($pack in $script:Packs) { $pack.urls = @("https://dxx-reality-setup-test.invalid/$($pack.name)") }
}

# --- Where setup keeps things, and its log -------------------------------------

if (-not $WorkDir) {
    $base = $env:LOCALAPPDATA
    if (-not $base) { $base = $env:TEMP }
    $WorkDir = Join-Path $base 'DXX-Reality'
}
$script:Work = $WorkDir
$script:LogDir = Join-Path $script:Work 'logs'
foreach ($d in @($script:Work, $script:LogDir)) {
    if (-not (Test-Path -LiteralPath $d)) { New-Item -ItemType Directory -Path $d -Force | Out-Null }
}
$stamp = Get-Date -Format 'yyyy-MM-dd_HHmmss'
$mode = 'setup'
if ($SaveLogs) { $mode = 'logs' }
if ($CopyScreenshots) { $mode = 'screenshots' }
$script:Transcript = Join-Path $script:LogDir "$mode-$stamp.txt"
$script:DetailLog = Join-Path $script:LogDir "$mode-$stamp-details.txt"
try { Start-Transcript -LiteralPath $script:Transcript -Force | Out-Null } catch { }
# Only the newest 20 logs are kept.
Get-ChildItem -LiteralPath $script:LogDir -Filter '*.txt' -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime -Descending | Select-Object -Skip 40 |
    ForEach-Object { Remove-Item -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue }

function Write-Detail([string]$text) {
    try { Add-Content -LiteralPath $script:DetailLog -Value ("[{0}] {1}" -f (Get-Date -Format 'HH:mm:ss'), $text) -Encoding UTF8 } catch { }
}

# --- The console ------------------------------------------------------------------

function Get-Width {
    $w = 80
    try { $w = [Console]::WindowWidth - 2 } catch { }
    if ($w -lt 50) { $w = 50 }
    if ($w -gt 100) { $w = 100 }
    return $w
}

# Prints text wrapped to the window, each line after the first indented like
# the first.
function Say([string]$text = '', [string]$color = 'Gray') {
    $width = Get-Width
    foreach ($para in ($text -split "`n")) {
        $indent = ''
        if ($para -match '^(\s+)') { $indent = $Matches[1] }
        $words = $para.Trim() -split ' +'
        $line = $indent
        foreach ($word in $words) {
            if ($line.Trim().Length -gt 0 -and ($line.Length + 1 + $word.Length) -gt $width) {
                Write-Host $line -ForegroundColor $color
                $line = $indent + '  ' + $word
                if ($indent.Length -eq 0) { $line = $word }
            } elseif ($line.Trim().Length -gt 0) {
                $line = $line + ' ' + $word
            } else {
                $line = $indent + $word
            }
        }
        Write-Host $line -ForegroundColor $color
    }
}
function Good([string]$text) { Say $text 'Green' }
function Warn([string]$text) { Say $text 'Yellow' }
function Bad([string]$text) { Say $text 'Red' }

$script:StepCount = 6
function Step([int]$n, [string]$title) {
    Write-Host ''
    Write-Host ("Step {0} of {1}: {2}" -f $n, $script:StepCount, $title) -ForegroundColor Cyan
    Write-Host ('-' * [Math]::Min(60, (Get-Width))) -ForegroundColor DarkCyan
    Write-Detail "== step $n $title"
}

function Ask-YesNo([string]$question, [bool]$default = $true) {
    if ($Unattended) { Say "$question (unattended: $default)"; return $default }
    # The capital letter is the answer Enter alone gives; either case is taken.
    $hint = '[Y/n]'
    if (-not $default) { $hint = '[y/N]' }
    while ($true) {
        $a = Read-Host "$question $hint"
        if ($null -eq $a) { return $default }
        $a = $a.Trim().ToLowerInvariant()
        if ($a -eq '') { return $default }
        if ($a -eq 'y' -or $a -eq 'yes') { return $true }
        if ($a -eq 'n' -or $a -eq 'no') { return $false }
        Say 'Please type Y for yes or N for no.'
    }
}

# A number from 1 to $max.
function Ask-Number([string]$question, [int]$max, [int]$default = 1) {
    if ($Unattended) { Say "$question (unattended: $default)"; return $default }
    while ($true) {
        $a = Read-Host "$question [$default]"
        if ($null -eq $a -or $a.Trim() -eq '') { return $default }
        $n = 0
        if ([int]::TryParse($a.Trim(), [ref]$n) -and $n -ge 1 -and $n -le $max) { return $n }
        Say "Please type a number from 1 to $max."
    }
}

function Wait-Enter([string]$text = 'Press Enter to continue') {
    if ($Unattended) { return }
    [void](Read-Host $text)
}

# Leaves setup: the closing line, and a pause when no launcher pauses. After
# a failure, it offers a bug report there and then.
function Exit-Setup([int]$code) {
    Write-Host ''
    if ($code -eq 1 -and -not $SaveLogs -and -not $CopyScreenshots -and -not $script:InReport) {
        Say "Setup's log is in $($script:LogDir)." 'DarkGray'
        if (-not $Unattended -and (Ask-YesNo 'Save a bug report now (a zip on your Desktop you can look through and email to us)?' $true)) {
            try { [void](New-BugReport -AfterFailure) } catch { Bad "Couldn't save the report: $($_.Exception.Message)" }
        } else {
            Say "If you'd like help later, double-click ""Save logs for a bug report"" and email the zip it makes to $BugEmail with what happened." 'DarkGray'
        }
    }
    Write-Detail "exit $code"
    try { Stop-Transcript | Out-Null } catch { }
    if (-not $FromLauncher -and -not $Unattended) { [void](Read-Host 'Press Enter to close') }
    exit $code
}

# --- Running programs --------------------------------------------------------------

function Format-Arg([string]$a) {
    if ($a -eq '') { return '""' }
    if ($a -notmatch '[\s"]') { return $a }
    $a = $a -replace '(\\*)"', '$1$1\"'
    $a = $a -replace '(\\+)$', '$1$1'
    return '"' + $a + '"'
}

# Runs a program with its output captured, giving up after $seconds. Never
# waits for anything the program leaves running (adb's server). -Quiet: its
# output isn't written to setup's log (system logs, file copies).
# -Skippable: pressing S stops it and sets $script:ExtrasSkipped.
function Invoke-Tool([string]$file, [string[]]$arguments, [int]$seconds = 60, [switch]$Quiet, [switch]$Skippable) {
    $argText = ($arguments | ForEach-Object { Format-Arg $_ }) -join ' '
    $result = New-Object psobject -Property @{ Code = -1; Out = ''; Err = ''; TimedOut = $false }
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $file
    $psi.Arguments = $argText
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    try {
        $psi.StandardOutputEncoding = [Text.Encoding]::UTF8
        $psi.StandardErrorEncoding = [Text.Encoding]::UTF8
    } catch { }
    $p = New-Object System.Diagnostics.Process
    $p.StartInfo = $psi
    try {
        [void]$p.Start()
    } catch {
        $result.Err = $_.Exception.Message
        Write-Detail "run $file $argText -> could not start: $($result.Err)"
        return $result
    }
    $outTask = $p.StandardOutput.ReadToEndAsync()
    $errTask = $p.StandardError.ReadToEndAsync()
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $finished = $false
    while ($true) {
        if ($p.WaitForExit(300)) { $finished = $true; break }
        if ($clock.Elapsed.TotalSeconds -gt $seconds) { break }
        if ($Skippable -and (Test-KeyS)) { $script:ExtrasSkipped = $true; break }
    }
    if ($finished) {
        $result.Code = $p.ExitCode
    } else {
        $result.TimedOut = $true
        $result.Code = -2
        try { $p.Kill() } catch { }
    }
    try { if ($outTask.Wait(3000)) { $result.Out = $outTask.Result } } catch { }
    try { if ($errTask.Wait(3000)) { $result.Err = $errTask.Result } } catch { }
    if ($null -eq $result.Out) { $result.Out = '' }
    if ($null -eq $result.Err) { $result.Err = '' }
    $shown = ''
    if (-not $Quiet) {
        $shown = ($result.Out + ' | ' + $result.Err).Trim()
        if ($shown.Length -gt 600) { $shown = $shown.Substring(0, 600) + '...' }
    }
    Write-Detail ("run {0} {1} -> {2}{3}: {4}" -f (Split-Path -Leaf $file), $argText, $result.Code, $(if ($result.TimedOut) { ' (stopped)' } else { '' }), $shown)
    return $result
}

$script:Adb = $null
$script:Serial = $null
$script:OutOfSpace = $false

function Adb([string[]]$arguments, [int]$seconds = 60, [switch]$Quiet) {
    return Invoke-Tool $script:Adb $arguments $seconds -Quiet:$Quiet
}
function AdbS([string[]]$arguments, [int]$seconds = 60, [switch]$Quiet, [switch]$Skippable) {
    return Invoke-Tool $script:Adb (@('-s', $script:Serial) + $arguments) $seconds -Quiet:$Quiet -Skippable:$Skippable
}
function Shell([string]$command, [int]$seconds = 60, [switch]$Quiet) {
    return AdbS @('shell', $command) $seconds -Quiet:$Quiet
}

# --- Step 1: finding Descent ------------------------------------------------------

$SkipDirs = @('$Recycle.Bin', 'System Volume Information', 'WindowsApps', 'WinSxS', 'node_modules', '.git',
              'Windows', 'Config.Msi', 'Recovery', 'PerfLogs', 'MSOCache')

# Looks for descent.hog (and DXX-Rebirth's packs) under each folder, to $depth
# levels, for at most $seconds (0: no limit). Adds what it finds to $found.
function Find-GameFiles([string[]]$roots, [int]$depth, [double]$seconds, $found, [switch]$Progress, [switch]$SkipAppData) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    if ($Progress) { Say '  (Press S to stop searching.)' 'DarkGray' }
    $stack = New-Object System.Collections.Stack
    foreach ($r in $roots) {
        if ($r -and (Test-Path -LiteralPath $r -PathType Container)) { $stack.Push(@($r, 0)) }
    }
    $count = 0
    $lastShown = 0
    while ($stack.Count -gt 0) {
        if ($seconds -gt 0 -and $clock.Elapsed.TotalSeconds -gt $seconds) {
            Write-Detail "search stopped after $seconds s with $($stack.Count) folders left"
            break
        }
        if ($Progress -and ($count % 50) -eq 0 -and (Test-KeyS)) {
            Say '  Stopped searching.'
            break
        }
        $item = $stack.Pop()
        $dir = [string]$item[0]
        $level = [int]$item[1]
        $count++
        try {
            $info = New-Object System.IO.DirectoryInfo($dir)
            foreach ($f in $info.GetFiles('descent.hog')) { $found.Hogs.Add($f.FullName) }
            foreach ($f in $info.GetFiles('d1xr-*.dxa')) { $found.Packs.Add($f.FullName) }
            if ($level -lt $depth) {
                foreach ($sub in $info.GetDirectories()) {
                    if ($SkipDirs -contains $sub.Name) { continue }
                    if ($SkipAppData -and $sub.Name -eq 'AppData') { continue }
                    $stack.Push(@($sub.FullName, ($level + 1)))
                }
            }
        } catch {
        }
        if ($Progress -and ($clock.Elapsed.TotalSeconds - $lastShown) -ge 5) {
            $lastShown = $clock.Elapsed.TotalSeconds
            Write-Host ("  ... {0} folders searched" -f $count) -ForegroundColor DarkGray
        }
    }
    Write-Detail ("searched {0} folders in {1:N1} s under: {2}" -f $count, $clock.Elapsed.TotalSeconds, ($roots -join '; '))
}

function New-Found {
    return New-Object psobject -Property @{
        Hogs = New-Object System.Collections.Generic.List[string]
        Packs = New-Object System.Collections.Generic.List[string]
    }
}

# The names in a Descent hog file, or $null if it isn't one or is damaged.
# A Descent hog file's entries (name to size), or $null if it isn't one or is
# damaged.
function Read-HogEntries([string]$path) {
    $fs = $null
    try {
        $fs = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
        $br = New-Object IO.BinaryReader($fs)
        $sig = $br.ReadBytes(3)
        if ($sig.Length -ne 3 -or $sig[0] -ne 68 -or $sig[1] -ne 72 -or $sig[2] -ne 70) { return $null }
        $entries = @{}
        $len = $fs.Length
        while (($fs.Position + 17) -le $len -and $entries.Count -lt 10000) {
            $nameBytes = $br.ReadBytes(13)
            $size = $br.ReadInt32()
            if ($size -lt 0 -or ($fs.Position + $size) -gt $len) { return $null }
            $end = [Array]::IndexOf($nameBytes, [byte]0)
            if ($end -lt 0) { $end = 13 }
            $entries[([Text.Encoding]::ASCII.GetString($nameBytes, 0, $end)).ToLowerInvariant()] = $size
            [void]$fs.Seek($size, [IO.SeekOrigin]::Current)
        }
        if ($fs.Position -ne $len) { return $null }
        return $entries
    } catch {
        return $null
    } finally {
        if ($fs) { $fs.Dispose() }
    }
}

# True if the hog holds every one of the levels, each of a real level's size.
function Test-Levels($entries, [int]$count, [string]$ext) {
    for ($i = 1; $i -le $count; $i++) {
        $name = 'level{0:D2}.{1}' -f $i, $ext
        if (-not $entries.ContainsKey($name) -or $entries[$name] -lt 1000) { return $false }
    }
    return $true
}

function Get-Sha256([string]$path) {
    try { return (Get-FileHash -LiteralPath $path -Algorithm SHA256 -ErrorAction Stop).Hash } catch { return '' }
}

# What kind of Descent a folder holds: full, demo, damaged, nopig or other.
# Checked: the fingerprints of both files are those of a known version (the
# 1.5 sold by GOG and Steam, or the demo). A complete copy of another version
# is offered as unverified.
function Test-GameFolder([string]$hogPath) {
    $folder = Split-Path -Parent $hogPath
    $r = New-Object psobject -Property @{ Folder = $folder; Hog = $hogPath; Pig = $null; Kind = 'other'; Checked = $false; Label = '' }
    $pig = Get-ChildItem -LiteralPath $folder -Filter 'descent.pig' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $pig) {
        $r.Kind = 'nopig'
        $r.Label = 'descent.pig is missing from this folder'
        return $r
    }
    $r.Pig = $pig.FullName
    $hogSize = (Get-Item -LiteralPath $hogPath).Length
    $entries = Read-HogEntries $hogPath
    $damaged = "the files here don't look like a complete copy of Descent (damaged or incomplete)"
    if ($null -eq $entries -or $pig.Length -lt 2MB) {
        $r.Kind = 'damaged'
        $r.Label = $damaged
    } elseif (Test-Levels $entries 27 'rdl') {
        if ($hogSize -lt 4MB) {
            $r.Kind = 'damaged'
            $r.Label = $damaged
        } else {
            $r.Kind = 'full'
            if ((Get-Sha256 $hogPath) -eq $KnownGame.full.hog -and (Get-Sha256 $pig.FullName) -eq $KnownGame.full.pig) {
                $r.Checked = $true
                $r.Label = 'the full game, version 1.5 (checked)'
            } else {
                $r.Label = "the full game, unverified (a version setup doesn't know)"
            }
        }
    } elseif (Test-Levels $entries 7 'sdl') {
        $r.Kind = 'demo'
        if ((Get-Sha256 $hogPath) -eq $KnownGame.demo.hog -and (Get-Sha256 $pig.FullName) -eq $KnownGame.demo.pig) {
            $r.Checked = $true
            $r.Label = 'the free demo (shareware), the first 7 levels (checked)'
        } else {
            $r.Label = "the free demo (shareware), unverified (a version setup doesn't know)"
        }
    } elseif ($entries.Keys | Where-Object { $_ -match '^level\d\d\.(rdl|sdl)$' }) {
        $r.Kind = 'damaged'
        $r.Label = $damaged
    } else {
        $r.Label = "a descent.hog with no Descent levels in it"
    }
    Write-Detail ("game folder {0}: {1} (checked {2})" -f $folder, $r.Kind, $r.Checked)
    return $r
}

function Get-RegistryValue([string]$key, [string]$name) {
    try {
        $v = Get-ItemProperty -LiteralPath $key -ErrorAction Stop
        $p = $v.PSObject.Properties[$name]
        if ($p) { return [string]$p.Value }
    } catch { }
    return $null
}

# Where Descent is usually installed: Steam's libraries, GOG, the programs
# Windows knows about, and the usual game folders on each drive.
function Get-LikelyFolders {
    $list = New-Object System.Collections.Generic.List[string]
    # Steam
    $steamRoots = @()
    foreach ($k in @('HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'HKLM:\SOFTWARE\Valve\Steam')) {
        foreach ($n in @('SteamPath', 'InstallPath')) {
            $v = Get-RegistryValue $k $n
            if ($v) { $steamRoots += ($v -replace '/', '\') }
        }
    }
    if (${env:ProgramFiles(x86)}) { $steamRoots += (Join-Path ${env:ProgramFiles(x86)} 'Steam') }
    if ($env:ProgramFiles) { $steamRoots += (Join-Path $env:ProgramFiles 'Steam') }
    $libraries = @()
    foreach ($root in ($steamRoots | Select-Object -Unique)) {
        if (-not (Test-Path -LiteralPath $root)) { continue }
        $libraries += $root
        foreach ($vdf in @((Join-Path $root 'steamapps\libraryfolders.vdf'), (Join-Path $root 'config\libraryfolders.vdf'))) {
            if (-not (Test-Path -LiteralPath $vdf)) { continue }
            $text = ''
            try { $text = [IO.File]::ReadAllText($vdf) } catch { }
            foreach ($m in [regex]::Matches($text, '"(?:path|\d+)"\s+"([A-Za-z]:\\\\[^"]*)"')) {
                $libraries += ($m.Groups[1].Value -replace '\\\\', '\')
            }
        }
    }
    foreach ($lib in ($libraries | Select-Object -Unique)) {
        $common = Join-Path $lib 'steamapps\common'
        if (Test-Path -LiteralPath $common) {
            Get-ChildItem -LiteralPath $common -Directory -Filter 'Descent*' -ErrorAction SilentlyContinue |
                ForEach-Object { $list.Add($_.FullName) }
        }
    }
    # GOG
    foreach ($k in @('HKLM:\SOFTWARE\WOW6432Node\GOG.com\Games', 'HKLM:\SOFTWARE\GOG.com\Games', 'HKCU:\SOFTWARE\GOG.com\Games')) {
        Get-ChildItem -LiteralPath $k -ErrorAction SilentlyContinue | ForEach-Object {
            $name = Get-RegistryValue $_.PSPath 'gameName'
            $path = Get-RegistryValue $_.PSPath 'path'
            if ($name -match 'Descent' -and $path) { $list.Add($path) }
        }
    }
    # Programs Windows knows about
    foreach ($k in @('HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall',
                     'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall',
                     'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall')) {
        Get-ChildItem -LiteralPath $k -ErrorAction SilentlyContinue | ForEach-Object {
            $name = Get-RegistryValue $_.PSPath 'DisplayName'
            $path = Get-RegistryValue $_.PSPath 'InstallLocation'
            if ($name -match 'Descent|Rebirth' -and $path) { $list.Add($path.Trim('"')) }
        }
    }
    # The usual folders on each drive
    $drives = @()
    try {
        $drives = [IO.DriveInfo]::GetDrives() | Where-Object { $_.IsReady -and $_.DriveType -eq 'Fixed' } | ForEach-Object { $_.RootDirectory.FullName }
    } catch { $drives = @('C:\') }
    foreach ($d in $drives) {
        foreach ($sub in @('.', 'Games', 'GOG Games', 'GOG Galaxy\Games', 'Program Files (x86)\GOG Galaxy\Games',
                           'Program Files (x86)\GOG.com', 'Program Files\GOG Galaxy\Games', 'SteamLibrary\steamapps\common',
                           'Program Files (x86)\Steam\steamapps\common', 'DOS', 'DOSGAMES', 'DOSBox', 'Program Files (x86)',
                           'Program Files')) {
            $p = Join-Path $d $sub
            if (-not (Test-Path -LiteralPath $p)) { continue }
            Get-ChildItem -LiteralPath $p -Directory -ErrorAction SilentlyContinue |
                Where-Object { $_.Name -match 'Descent|D1X|DXX|Rebirth' } |
                ForEach-Object { $list.Add($_.FullName) }
        }
    }
    return ,($list.ToArray() | Select-Object -Unique)
}

function Get-UserFolders {
    $list = @()
    foreach ($name in @('Desktop', 'MyDocuments')) {
        try { $p = [Environment]::GetFolderPath($name); if ($p) { $list += $p } } catch { }
    }
    if ($env:USERPROFILE) {
        $list += (Join-Path $env:USERPROFILE 'Downloads')
        $list += (Join-Path $env:USERPROFILE 'Desktop')
        $list += (Join-Path $env:USERPROFILE 'Documents')
        $list += (Join-Path $env:USERPROFILE 'Games')
    }
    foreach ($od in @($env:OneDrive, $env:OneDriveConsumer, $env:OneDriveCommercial)) {
        if ($od) { $list += $od }
    }
    return ,($list | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -Unique)
}

# Sorts what was found into usable copies (best first) and the rest.
function Get-Candidates($found) {
    $seen = @{}
    $all = @()
    foreach ($hog in $found.Hogs) {
        $folder = (Split-Path -Parent $hog).TrimEnd('\').ToLowerInvariant()
        if ($seen.ContainsKey($folder)) { continue }
        $seen[$folder] = $true
        $all += (Test-GameFolder $hog)
    }
    $rank = @{ full = 0; demo = 1; other = 2; nopig = 3; damaged = 4 }
    return ,@($all | Sort-Object @{ Expression = { $rank[$_.Kind] } }, @{ Expression = { -not $_.Checked } }, @{ Expression = { $_.Folder } })
}

function Select-FolderWindow {
    try {
        Add-Type -AssemblyName System.Windows.Forms -ErrorAction Stop
        $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
        $dlg.Description = 'Choose the folder where Descent is installed (the one with descent.hog in it, or a folder above it).'
        $dlg.ShowNewFolderButton = $false
        $owner = New-Object System.Windows.Forms.Form
        $owner.TopMost = $true
        $owner.ShowInTaskbar = $false
        $answer = $dlg.ShowDialog($owner)
        $owner.Dispose()
        if ($answer -eq [System.Windows.Forms.DialogResult]::OK) { return $dlg.SelectedPath }
        return ''
    } catch {
        Write-Detail "folder window: $($_.Exception.Message)"
        return $null
    }
}

function Read-FolderPath {
    Say 'Type or paste the folder where Descent is installed (the one with descent.hog in it), then press Enter. You can also drag the folder into this window.'
    $p = Read-Host 'Folder'
    if (-not $p) { return '' }
    $p = [Environment]::ExpandEnvironmentVariables($p.Trim().Trim('"').Trim("'").Trim())
    if ($p -match '\.(hog|pig)$') { $p = Split-Path -Parent $p }
    return $p
}

# Looks inside one folder the player chose (and below it).
function Find-InFolder([string]$folder) {
    $found = New-Found
    if (-not $folder) { return $found }
    if (-not (Test-Path -LiteralPath $folder -PathType Container)) {
        Warn "That folder doesn't exist: $folder"
        return $found
    }
    Say "Looking in $folder ..."
    Find-GameFiles @($folder) 6 120 $found -Progress
    return $found
}

$script:Game = $null
$script:FoundPacks = @()
# (Build 151, December 20) No copy of Descent: DXX-Reality goes on the headset
# without game files, and the game itself offers to download the free 1994
# shareware there. Setup never copies the shareware, so it can't replace a
# full copy already on the headset.
$script:SharewareOnly = $false

# Offers the copies found, best first. Returns the chosen one, or $null.
function Choose-Game($candidates) {
    $usable = @($candidates | Where-Object { $_.Kind -eq 'full' -or $_.Kind -eq 'demo' })
    $unusable = @($candidates | Where-Object { $_.Kind -ne 'full' -and $_.Kind -ne 'demo' })
    foreach ($u in $unusable) { Warn ("Found descent.hog in {0}, but {1}." -f $u.Folder, $u.Label) }
    if ($usable.Count -eq 0) { return $null }
    $pick = $null
    if ($usable.Count -eq 1) {
        Say ''
        Say "Found Descent in:"
        Say ("  {0}" -f $usable[0].Folder) 'White'
        Say ("  ({0})" -f $usable[0].Label)
        if (Ask-YesNo 'Use this copy?' $true) { $pick = $usable[0] }
    } else {
        Say ''
        Say 'Found these copies of Descent:'
        for ($i = 0; $i -lt $usable.Count; $i++) {
            Say ("  {0}. {1}" -f ($i + 1), $usable[$i].Folder) 'White'
            Say ("     ({0})" -f $usable[$i].Label)
        }
        Say ("  {0}. None of these" -f ($usable.Count + 1))
        $n = Ask-Number 'Which one should setup use?' ($usable.Count + 1) 1
        if ($n -le $usable.Count) { $pick = $usable[$n - 1] }
    }
    if ($pick -and $pick.Kind -eq 'full' -and -not $pick.Checked) {
        Warn "Setup doesn't recognize this version of Descent (it knows the 1.5 version sold by GOG and Steam). A complete copy of another version should work, but if the game misbehaves, try a GOG or Steam copy."
    }
    if ($pick -and $pick.Kind -eq 'demo') {
        # (Build 151) The shareware: the game downloads its own copy in the
        # headset, so this one isn't copied.
        Say 'This is the free shareware of Descent (the first 7 levels). DXX-Reality downloads the shareware itself in the headset, so setup does not copy these files. To play the full game later, run setup again with your own copy of Descent.'
        if (Ask-YesNo 'Install DXX-Reality to play the free shareware?' $true) { return 'shareware' }
        return $null
    }
    return $pick
}

function Find-Game {
    Step 1 'Find your copy of Descent'
    Say 'DXX-Reality plays the original Descent from your own copy of the game: it needs descent.hog and descent.pig from your Descent folder. No copy yet? You can play the free 1994 shareware (the first 7 levels) instead.'
    $found = New-Found
    $choice = $null
    if ($GameDir) {
        $found = Find-InFolder $GameDir
        $script:FoundPacks = @($found.Packs)
        $choice = Choose-Game (Get-Candidates $found)
        if (-not $choice -and $Unattended) { Bad "No usable copy of Descent in $GameDir"; Exit-Setup 1 }
    } else {
        Say ''
        Say 'Looking in Steam, GOG and the usual game folders...'
        # (Not @(...): the list would arrive as one name, its folders joined.)
        Find-GameFiles (Get-LikelyFolders) 4 45 $found
        $candidates = Get-Candidates $found
        # A copy whose fingerprints setup knows is offered at once; otherwise
        # it also looks in its own folder and your personal folders.
        if (-not @($candidates | Where-Object { $_.Checked -and $_.Kind -eq 'full' }).Count) {
            Say 'Looking in your Desktop, Documents, Downloads and OneDrive folders...'
            Find-GameFiles @($script:Top, (Split-Path -Parent $script:Top)) 3 15 $found
            Find-GameFiles (Get-UserFolders) 6 45 $found -Progress -SkipAppData
            $candidates = Get-Candidates $found
        }
        $script:FoundPacks = @($found.Packs)
        $choice = Choose-Game $candidates
    }
    while (-not $choice) {
        if ($Unattended) { Bad 'No copy of Descent found.'; Exit-Setup 1 }
        Say ''
        Say 'Where is your copy of Descent?'
        Say '  1. Choose its folder in a window'
        Say '  2. Type or paste its folder'
        Say '     (Steam: right-click Descent, then Manage, then Browse local files. GOG Galaxy: Descent, then the settings button, then Manage installation, then Show folder. Copy the address from the top of the window.)'
        Say '  3. Search every drive on this PC (this can take a few minutes; press S to stop)'
        Say "  4. I don't have Descent: install DXX-Reality to play the free shareware (the first 7 levels)"
        Say '  5. Quit setup'
        $n = Ask-Number 'Choose 1 to 5' 5 1
        $more = $null
        switch ($n) {
            1 {
                $folder = Select-FolderWindow
                if ($null -eq $folder) {
                    Warn "The folder window couldn't open here."
                    $folder = Read-FolderPath
                }
                $more = Find-InFolder $folder
            }
            2 { $more = Find-InFolder (Read-FolderPath) }
            3 {
                $more = New-Found
                $drives = @()
                try {
                    $drives = [IO.DriveInfo]::GetDrives() |
                        Where-Object { $_.IsReady -and ($_.DriveType -eq 'Fixed' -or $_.DriveType -eq 'Removable' -or $_.DriveType -eq 'CDRom') } |
                        ForEach-Object { $_.RootDirectory.FullName }
                } catch { $drives = @('C:\') }
                Say ("Searching {0} ..." -f ($drives -join ', '))
                Find-GameFiles @($drives) 12 0 $more -Progress
            }
            4 {
                # (Build 151) The free shareware, downloaded by the game in the headset.
                Say ''
                Say 'Setup installs DXX-Reality without game files. When you start it in the headset, it offers to download the free shareware (the headset needs to be online).'
                Say 'For the full game later: Descent (the first game) is sold by GOG and on Steam, usually together with Descent 2:'
                foreach ($l in $StoreLinks) { Say "  $l" 'White' }
                Say 'Install it on this PC, then run setup again: it will find it, and your pilots carry over.'
                $choice = 'shareware'
            }
            5 { Exit-Setup 2 }
        }
        if ($more) {
            $script:FoundPacks = @($script:FoundPacks) + @($more.Packs)
            $c = Get-Candidates $more
            if (@($c).Count -eq 0) { Warn 'No descent.hog there.' }
            $choice = Choose-Game $c
        }
    }
    if ($choice -eq 'shareware') {
        $script:SharewareOnly = $true
        Good 'Installing DXX-Reality for the free shareware.'
        return
    }
    $script:Game = $choice
    Good ("Using Descent from {0}" -f $choice.Folder)
    # The packs DXX-Rebirth's players may already have, beside the game.
    $script:FoundPacks = @($script:FoundPacks) + @(Get-ChildItem -LiteralPath $choice.Folder -Filter 'd1xr-*.dxa' -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName })
}

# --- Step 2: Google's adb ---------------------------------------------------------

function Set-Tls {
    try {
        [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    } catch { }
}

# True once the player pressed S during the extras' downloads: they are
# skipped, and nothing else is tried for them.
$script:ExtrasSkipped = $false

# True if S was pressed (for the optional extras).
function Test-KeyS {
    try {
        while ([Console]::KeyAvailable) {
            $k = [Console]::ReadKey($true)
            if ($k.Key -eq 'S') { return $true }
        }
    } catch { }
    return $false
}

# Downloads $url to $dest, each way given at most $seconds in all, and
# given up when nothing more arrives for 45 seconds, so a server that is
# down or stuck never holds setup up. $size (if known) shows progress.
# -Skippable (the optional extras): pressing S stops it and sets
# $script:ExtrasSkipped, and only .NET's downloader and curl are tried.
# Returns $true if a file arrived (whether it is the right one is checked by
# the caller).
# $seconds is for the whole download, every way of trying it: each way gets
# what is left of it, and of the extras' 30 minutes (Get-ExtrasSeconds).
function Get-Download([string]$url, [string]$dest, [int]$seconds = 300, [long]$size = 0, [switch]$Skippable) {
    Set-Tls
    if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Force -ErrorAction SilentlyContinue }
    $overall = [Diagnostics.Stopwatch]::StartNew()
    # 1. .NET's own downloader (it uses Windows' proxy settings), watched here.
    $wc = $null
    $stalled = $false
    try {
        $wc = New-Object System.Net.WebClient
        $wc.Headers.Add('User-Agent', 'DXX-Reality-Setup')
        $task = $wc.DownloadFileTaskAsync([Uri]$url, $dest)
        $clock = [Diagnostics.Stopwatch]::StartNew()
        $lastShown = 0
        $lastLength = -1
        $lastGrowth = 0
        while (-not $task.IsCompleted) {
            Start-Sleep -Milliseconds 300
            $t = $clock.Elapsed.TotalSeconds
            $have = 0
            try { $have = (Get-Item -LiteralPath $dest -ErrorAction Stop).Length } catch { }
            if ($have -ne $lastLength) { $lastLength = $have; $lastGrowth = $t }
            if ($t -gt $seconds -or ($t - $lastGrowth) -gt 45) { $stalled = $true; Write-Detail "download $url : stopped after $([int]$t) s ($have bytes)"; break }
            if ($Skippable -and (Test-KeyS)) { $script:ExtrasSkipped = $true; break }
            if ($size -gt 5MB -and ($t - $lastShown) -ge 5) {
                $lastShown = $t
                Write-Host ("    ... {0:N0} of {1:N0} MB" -f ($have / 1MB), ($size / 1MB)) -ForegroundColor DarkGray
            }
        }
        if ($task.IsCompleted -and -not $task.IsFaulted -and -not $task.IsCanceled) {
            if ((Test-Path -LiteralPath $dest) -and (Get-Item -LiteralPath $dest).Length -gt 0) { Write-Detail "downloaded $url"; return $true }
        } elseif ($task.IsFaulted) {
            Write-Detail ("download $url : {0}" -f $task.Exception.GetBaseException().Message)
        } else {
            $wc.CancelAsync()
            for ($i = 0; $i -lt 20 -and -not $task.IsCompleted; $i++) { Start-Sleep -Milliseconds 250 }
        }
    } catch {
        Write-Detail "download $url (WebClient): $($_.Exception.Message)"
    } finally {
        if ($wc) { $wc.Dispose() }
    }
    if ($Skippable -and ($script:ExtrasSkipped -or $stalled)) {
        # Skipped, or the server is stuck: not tried again another way.
        Remove-Item -LiteralPath $dest -Force -ErrorAction SilentlyContinue
        return $false
    }
    # 2. Windows' curl (Windows 10 from 2018 on), with its own limits: what
    #    is left of the allowance (not all of it again).
    $left = Get-ExtrasSeconds ($seconds - [int][Math]::Ceiling($overall.Elapsed.TotalSeconds))
    if ($left -lt 1) {
        Write-Detail "download $url : no time left for curl"
        Remove-Item -LiteralPath $dest -Force -ErrorAction SilentlyContinue
        return $false
    }
    $curl = Join-Path $env:SystemRoot 'System32\curl.exe'
    if (Test-Path -LiteralPath $curl) {
        $r = Invoke-Tool $curl @('-L', '-f', '-s', '-S', '--connect-timeout', ([string][Math]::Min(30, $left)), '--max-time', [string]$left,
                                 '--speed-time', '45', '--speed-limit', '1024', '-o', $dest, $url) ($left + 10) -Skippable:$Skippable
        if ($Skippable -and $script:ExtrasSkipped) { Remove-Item -LiteralPath $dest -Force -ErrorAction SilentlyContinue; return $false }
        if ($r.Code -eq 0 -and (Test-Path -LiteralPath $dest) -and (Get-Item -LiteralPath $dest).Length -gt 0) { return $true }
    }
    if ($Skippable) { return $false }
    # 3. Windows' background downloader (BITS), given up when it makes no
    #    progress for 45 seconds (it would otherwise retry for days), or at
    #    the end of what is left of the allowance.
    $left = Get-ExtrasSeconds ($seconds - [int][Math]::Ceiling($overall.Elapsed.TotalSeconds))
    if ($left -lt 1) { Write-Detail "download $url : no time left for BITS"; return $false }
    $job = $null
    try {
        Import-Module BitsTransfer -ErrorAction Stop
        $job = Start-BitsTransfer -Source $url -Destination $dest -Asynchronous -ErrorAction Stop
        $clock = [Diagnostics.Stopwatch]::StartNew()
        $lastBytes = -1
        $lastGrowth = 0
        while (@('Queued', 'Connecting', 'Transferring', 'TransientError') -contains [string]$job.JobState) {
            Start-Sleep -Seconds 1
            $t = $clock.Elapsed.TotalSeconds
            $bytes = [long]$job.BytesTransferred
            if ($bytes -ne $lastBytes) { $lastBytes = $bytes; $lastGrowth = $t }
            if ($t -gt $left -or ($t - $lastGrowth) -gt 45) { break }
        }
        if ([string]$job.JobState -eq 'Transferred') {
            Complete-BitsTransfer -BitsJob $job -ErrorAction Stop
            $job = $null
            if ((Test-Path -LiteralPath $dest) -and (Get-Item -LiteralPath $dest).Length -gt 0) { Write-Detail "downloaded $url (BITS)"; return $true }
        } else {
            Write-Detail "download $url (BITS): $($job.JobState)"
        }
    } catch {
        Write-Detail "download $url (BITS): $($_.Exception.Message)"
    } finally {
        if ($job) { try { Remove-BitsTransfer -BitsJob $job -ErrorAction SilentlyContinue } catch { } }
    }
    return $false
}

function Expand-Zip([string]$zip, [string]$dest) {
    try {
        Expand-Archive -LiteralPath $zip -DestinationPath $dest -Force -ErrorAction Stop
        return $true
    } catch {
        Write-Detail "Expand-Archive: $($_.Exception.Message)"
    }
    try {
        Add-Type -AssemblyName System.IO.Compression.FileSystem -ErrorAction Stop
        [IO.Compression.ZipFile]::ExtractToDirectory($zip, $dest)
        return $true
    } catch {
        Write-Detail "ZipFile: $($_.Exception.Message)"
    }
    return $false
}

# An adb that answers "adb version", or $null.
# True if Windows confirms that Google signed adb.exe and the two libraries
# beside it (as it does every copy of Google's platform-tools).
function Test-GoogleSigned([string]$folder) {
    foreach ($f in @('adb.exe', 'AdbWinApi.dll', 'AdbWinUsbApi.dll')) {
        $path = Join-Path $folder $f
        if (-not (Test-Path -LiteralPath $path)) { Write-Detail "not Google's adb: no $path"; return $false }
        try {
            $sig = Get-AuthenticodeSignature -LiteralPath $path -ErrorAction Stop
            $who = ''
            if ($sig.SignerCertificate) { $who = $sig.SignerCertificate.Subject }
            if ([string]$sig.Status -ne 'Valid' -or $who -notmatch '^CN=Google LLC, O=Google LLC') {
                Write-Detail "not Google's adb: $path ($($sig.Status); $who)"
                return $false
            }
        } catch {
            Write-Detail "signature of $path : $($_.Exception.Message)"
            return $false
        }
    }
    return $true
}

# The version of a working adb, or $null. It is run only if it is Google's,
# signed (-AdbPath, for tests, is taken as it is).
function Test-Adb([string]$path) {
    if (-not $path -or -not (Test-Path -LiteralPath $path)) { return $null }
    if ($path -ne $AdbPath -and -not (Test-GoogleSigned (Split-Path -Parent $path))) { return $null }
    $r = Invoke-Tool $path @('version') 20
    if ($r.Out -match 'Android Debug Bridge version ([0-9.]+)') {
        $v = $Matches[1]
        if ($r.Out -match 'Version ([0-9.]+-[0-9]+)') { $v = $Matches[1] }
        return $v
    }
    return $null
}

# Unpacks a platform-tools zip into setup's folder, if it is the known one or
# its programs are Google's, signed. Returns adb.exe's path, or $null.
function Install-PlatformTools([string]$zip) {
    $knownZip = ((Get-Sha256 $zip) -eq $PlatformTools.sha256)
    $tmp = Join-Path $script:Work ('unpack-' + (Get-Date -Format 'HHmmss'))
    if (-not (Expand-Zip $zip $tmp)) { return $null }
    $folder = Join-Path $tmp 'platform-tools'
    if (-not (Test-GoogleSigned $folder)) {
        if ($knownZip) { Write-Detail 'the known zip, but its signatures could not be confirmed here' }
        Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
        return $null
    }
    Write-Detail ("platform-tools zip: {0}; signed by Google" -f $(if ($knownZip) { 'the known version' } else { 'another version' }))
    $toolsDir = Join-Path $script:Work 'platform-tools'
    if (Test-Path -LiteralPath $toolsDir) {
        # An older copy, perhaps with its server still running from it.
        $oldAdb = Join-Path $toolsDir 'adb.exe'
        if (Test-GoogleSigned $toolsDir) { [void](Invoke-Tool $oldAdb @('kill-server') 15) }
        Remove-Item -LiteralPath $toolsDir -Recurse -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path -LiteralPath $toolsDir) { return (Join-Path $folder 'adb.exe') }   # still in use: kept where it is
    try {
        Move-Item -LiteralPath $folder -Destination $toolsDir -ErrorAction Stop
        Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
        return (Join-Path $toolsDir 'adb.exe')
    } catch {
        return (Join-Path $folder 'adb.exe')
    }
}

function Get-AdbFromGoogle {
    $zip = Join-Path $script:Work 'platform-tools-windows.zip'
    Say "Downloading Google's connection tool (adb, about 8 MB) from dl.google.com ..."
    if ((Get-Download $PlatformTools.url $zip 300) -and (Get-Sha256 $zip) -eq $PlatformTools.sha256) {
        $adb = Install-PlatformTools $zip
        Remove-Item -LiteralPath $zip -Force -ErrorAction SilentlyContinue
        if ($adb) { return $adb }
    }
    Write-Detail 'the known platform-tools not had; trying the latest'
    if (Get-Download $PlatformTools.latest $zip 300) {
        $adb = Install-PlatformTools $zip
        Remove-Item -LiteralPath $zip -Force -ErrorAction SilentlyContinue
        if ($adb) { return $adb }
    }
    return $null
}

# adb copies other tools on this PC may have, and a platform-tools zip
# downloaded by hand next to setup or in Downloads. Each is used only if its
# programs are Google's, signed (Test-Adb and Install-PlatformTools check).
function Get-OtherAdbs {
    $list = @()
    foreach ($p in @(
        (Join-Path $script:Top 'platform-tools\adb.exe'),
        $(if ($env:APPDATA) { Join-Path $env:APPDATA 'SideQuest\platform-tools\adb.exe' }),
        $(if ($env:LOCALAPPDATA) { Join-Path $env:LOCALAPPDATA 'Android\Sdk\platform-tools\adb.exe' }),
        $(if ($env:ProgramFiles) { Join-Path $env:ProgramFiles 'Meta Quest Developer Hub\resources\bin\adb.exe' }),
        $(if ($env:LOCALAPPDATA) { Join-Path $env:LOCALAPPDATA 'Programs\SideQuest\resources\app.asar.unpacked\build\platform-tools\adb.exe' })
    )) {
        if ($p) { $list += $p }
    }
    try {
        $cmd = Get-Command 'adb.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($cmd) { $list += $cmd.Path }
    } catch { }
    foreach ($dir in @($script:Top, $(if ($env:USERPROFILE) { Join-Path $env:USERPROFILE 'Downloads' }))) {
        if (-not $dir -or -not (Test-Path -LiteralPath $dir)) { continue }
        $zip = Get-ChildItem -LiteralPath $dir -Filter 'platform-tools*win*.zip' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
        if ($zip) {
            $adb = Install-PlatformTools $zip.FullName
            if ($adb) { $list += $adb }
        }
    }
    return ,$list
}

function Stop-OtherQuestTools {
    $others = @()
    try {
        $others = @(Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -match 'SideQuest|Developer Hub' } |
                   ForEach-Object { $_.ProcessName } | Select-Object -Unique)
    } catch { }
    if ($others.Count -gt 0 -and -not $Unattended) {
        Warn ("{0} is open. It has its own copy of the connection tool, and the two can get in each other's way. Please close it (check the system tray by the clock too)." -f ($others -join ' and '))
        Wait-Enter 'Press Enter when it is closed (or to carry on anyway)'
    }
}

function Start-AdbServer {
    try {
        $p = Start-Process -FilePath $script:Adb -ArgumentList 'start-server' -WindowStyle Hidden -PassThru -ErrorAction Stop
        if (-not $p.WaitForExit(30000)) { Write-Detail 'adb start-server still running after 30 s' }
    } catch {
        Write-Detail "start-server: $($_.Exception.Message)"
        [void](Adb @('start-server') 30)
    }
}

function Get-Adb {
    Step 2 "Get Google's connection tool (adb)"
    if ($AdbPath) {
        $v = Test-Adb $AdbPath
        if ($v) { $script:Adb = $AdbPath; Good "Using adb $v ($AdbPath)."; Start-AdbServer; return }
        Bad "The adb given ($AdbPath) doesn't work."
        Exit-Setup 1
    }
    $own = Join-Path $script:Work 'platform-tools\adb.exe'
    $v = Test-Adb $own
    if ($v) {
        $script:Adb = $own
        Good "Using Google's adb $v, downloaded by an earlier setup (its signature checked)."
    } else {
        $new = Get-AdbFromGoogle
        $v = Test-Adb $new
        if ($v) {
            $script:Adb = $new
            Good "Downloaded Google's adb $v and checked that it is Google's."
        } else {
            Warn "Couldn't download adb from Google. Looking for Google's adb already on this PC..."
            foreach ($p in (Get-OtherAdbs)) {
                $v = Test-Adb $p
                if ($v) { $script:Adb = $p; Good "Using Google's adb $v from $p"; break }
            }
        }
    }
    if (-not $script:Adb) {
        Bad "Setup couldn't get Google's connection tool (adb)."
        Say "Check that this PC is online, then run setup again. Or download it yourself, from Google only:"
        Say "  $PlatformToolsUrl" 'White'
        Say "and put the zip in this folder ($script:Top) without unpacking it, then run setup again. Setup checks that it is Google's before using it."
        Exit-Setup 1
    }
    Stop-OtherQuestTools
    Start-AdbServer
}

# --- Step 3: the headset ---------------------------------------------------------

$QuestDevices = @('eureka', 'panther', 'hollywood', 'seacliff', 'monterey')

function Get-Devices {
    $r = Adb @('devices', '-l') 20
    $list = @()
    foreach ($line in ($r.Out -split "`r?`n")) {
        if ($line -match '^\s*$' -or $line -match '^List of devices' -or $line -match '^\*') { continue }
        if ($line -match '^(\S+)\s+(device|unauthorized|offline|authorizing|connecting|no permissions|recovery|sideload|bootloader|host)\b(.*)$') {
            $rest = $Matches[3]
            $d = New-Object psobject -Property @{ Serial = $Matches[1]; State = $Matches[2]; Product = ''; Model = ''; Device = '' }
            if ($script:SeenSerials -notcontains $d.Serial) { $script:SeenSerials += $d.Serial }
            if ($rest -match 'product:(\S+)') { $d.Product = $Matches[1] }
            if ($rest -match 'model:(\S+)') { $d.Model = ($Matches[1] -replace '_', ' ') }
            if ($rest -match 'device:(\S+)') { $d.Device = $Matches[1] }
            $list += $d
        }
    }
    return ,$list
}

function Test-KeyQ {
    try {
        while ([Console]::KeyAvailable) {
            $k = [Console]::ReadKey($true)
            if ($k.Key -eq 'Q' -or $k.Key -eq 'Escape') { return $true }
        }
    } catch { }
    return $false
}

$script:Model = ''

function Connect-Headset([switch]$Quick) {
    if (-not $Quick) { Step 3 'Connect your headset' }
    Say 'Connect the headset to this PC with a USB-C cable and turn it on. (Developer Mode must be on for it: see "Turn on Developer Mode" on dxx-reality.net.)'
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $last = ''
    $driverHint = $false
    $restarted = $false
    $reconnected = $false
    $limit = 0
    if ($Unattended) { $limit = 60 }
    if ($Quick) { $limit = 45 }
    Say '(Setup keeps checking. Press Q to stop.)' 'DarkGray'
    while ($true) {
        $devices = Get-Devices
        $quests = @($devices | Where-Object { $QuestDevices -contains $_.Device -or $QuestDevices -contains $_.Product -or $_.Model -match 'Quest' })
        $others = @($devices | Where-Object { -not ($QuestDevices -contains $_.Device -or $QuestDevices -contains $_.Product -or $_.Model -match 'Quest') })
        # A device that is still waiting may not have said what it is yet.
        $waiting = @($others | Where-Object { $_.State -ne 'device' })
        $ready = @($quests | Where-Object { $_.State -eq 'device' })
        $state = 'none'
        if ($ready.Count -gt 0) { $state = 'ready' }
        elseif (@($quests + $waiting | Where-Object { $_.State -eq 'unauthorized' -or $_.State -eq 'authorizing' }).Count -gt 0) { $state = 'unauthorized' }
        elseif (@($quests + $waiting | Where-Object { $_.State -eq 'offline' -or $_.State -eq 'connecting' }).Count -gt 0) { $state = 'offline' }
        elseif (@($quests + $waiting | Where-Object { $_.State -eq 'no permissions' }).Count -gt 0) { $state = 'offline' }
        elseif ($others.Count -gt 0) { $state = 'other' }

        if ($state -eq 'ready') {
            $pick = $ready[0]
            if ($ready.Count -gt 1) {
                Say 'More than one headset is connected:'
                for ($i = 0; $i -lt $ready.Count; $i++) { Say ("  {0}. {1} ({2})" -f ($i + 1), $ready[$i].Model, $ready[$i].Serial) }
                $pick = $ready[(Ask-Number 'Which one?' $ready.Count 1) - 1]
            }
            $script:Serial = $pick.Serial
            $model = (Shell 'getprop ro.product.model' 15).Out.Trim()
            $device = (Shell 'getprop ro.product.device' 15).Out.Trim()
            if (-not $model) { $model = $pick.Model }
            $script:Model = $model
            Write-Detail "headset $($pick.Serial): model '$model', device '$device'"
            if ($device -eq 'monterey') {
                Bad "This is a first Quest ($model), which DXX-Reality doesn't support."
                Exit-Setup 1
            }
            Good "Connected: $model"
            return $true
        }
        if ($state -ne $last) {
            $last = $state
            Write-Host ''
            switch ($state) {
                'none' {
                    Say 'Waiting for the headset...' 'White'
                    Say '  - Use a cable that carries data, not one that only charges.'
                    Say "  - Put on the headset: if it asks ""Allow USB debugging?"", choose Allow. (Tick ""Always allow from this computer"" only if this is your own PC.)"
                }
                'unauthorized' {
                    Warn 'The headset is connected but has not allowed this PC yet.'
                    Say "  Put on the headset. In the ""Allow USB debugging?"" window, choose Allow. (Tick ""Always allow from this computer"" only if this is your own PC.)"
                    Say '  No window? Unplug the cable and plug it back in, then look again, also under Notifications.'
                }
                'offline' {
                    Warn 'The headset is connected but not answering.'
                    Say '  Unplug the cable, wait a few seconds and plug it back in.'
                }
                'other' {
                    Warn ("A device is connected ({0}), but it isn't a Meta Quest headset." -f (($others | ForEach-Object { if ($_.Model) { $_.Model } else { $_.Serial } }) -join ', '))
                    Say '  Connect the headset (you can leave the other device connected).'
                }
            }
        }
        $seconds = $clock.Elapsed.TotalSeconds
        if ($state -eq 'none' -and $seconds -gt 20 -and -not $driverHint) {
            $driverHint = $true
            Write-Host ''
            Warn 'Still no headset.'
            Say '  - Check that Developer Mode is on for this headset ("Turn on Developer Mode" on dxx-reality.net). Without it the headset can''t be seen by the PC.'
            Say '  - Try another USB port, directly on the PC rather than through a hub, or another cable.'
            Say "  - Some PCs need Meta's USB driver for the headset. It's on Meta's site:"
            Say "      $DriverPage" 'White'
            Say '    Unzip it, right-click android_winusb.inf and choose Install, then unplug and replug the headset.'
        }
        if ($state -eq 'none' -and $seconds -gt 40 -and -not $restarted) {
            $restarted = $true
            Write-Detail 'restarting the adb server'
            [void](Adb @('kill-server') 15)
            Start-AdbServer
        }
        if ($state -eq 'offline' -and $seconds -gt 30 -and -not $reconnected) {
            $reconnected = $true
            [void](Adb @('reconnect', 'offline') 15)
        }
        if ($limit -gt 0 -and $seconds -gt $limit) {
            Bad 'No headset found.'
            return $false
        }
        for ($i = 0; $i -lt 20; $i++) {
            if (Test-KeyQ) { Say 'Stopped.'; return $false }
            Start-Sleep -Milliseconds 100
        }
    }
}

# --- Files on the headset ------------------------------------------------------------

# A file on the headset: Exists, Size, Md5 ('' if md5sum isn't there, or
# with -SizeOnly).
function Get-RemoteFile([string]$path, [switch]$SizeOnly) {
    $r = Shell "stat -c %s '$path'" 30
    $info = New-Object psobject -Property @{ Exists = $false; Size = -1; Md5 = '' }
    if ($r.Code -eq 0 -and $r.Out.Trim() -match '^\d+$') {
        $info.Exists = $true
        $info.Size = [long]$r.Out.Trim()
        if ($SizeOnly) { return $info }
        $m = Shell "md5sum '$path'" 120
        if ($m.Code -eq 0 -and $m.Out -match '^([0-9a-fA-F]{32})') { $info.Md5 = $Matches[1].ToLowerInvariant() }
    }
    return $info
}

function Get-Md5([string]$path) {
    try { return (Get-FileHash -LiteralPath $path -Algorithm MD5 -ErrorAction Stop).Hash.ToLowerInvariant() } catch { return '' }
}

# True if the file on the headset is this one: same size and MD5. Where the
# headset can't give an MD5, the file is read back and checked here.
function Test-Arrived([string]$remote, [long]$size, [string]$md5) {
    $f = Get-RemoteFile $remote
    if (-not $f.Exists -or $f.Size -ne $size) { return $false }
    if ($f.Md5) { return ($f.Md5 -eq $md5) }
    $back = Join-Path $script:Work 'readback.tmp'
    Remove-Item -LiteralPath $back -Force -ErrorAction SilentlyContinue
    $r = AdbS @('pull', $remote, $back) ([int](60 + $size / 1MB * 4)) -Quiet
    $same = ($r.Code -eq 0 -and (Get-Md5 $back) -eq $md5)
    Remove-Item -LiteralPath $back -Force -ErrorAction SilentlyContinue
    Write-Detail "read back $remote : $same"
    return $same
}

# The state of the game's folder on the headset: exists, absent or unknown
# (the headset didn't say).
function Get-DeviceDirState {
    $r = Shell "ls '$($script:DeviceDir)'" 20
    if ($r.Code -eq 0) { return 'exists' }
    if (($r.Out + $r.Err) -match 'No such file') { return 'absent' }
    return 'unknown'
}

function Test-DeviceDir {
    return ((Get-DeviceDirState) -eq 'exists')
}

# The names in a folder on the headset (the game's, unless another is given),
# hidden ones too, each folder's name ending in /; $null if they can't be read.
function Get-DeviceDirNames([string]$dir = $script:DeviceDir) {
    $r = Shell "ls -ap '$dir'" 30
    if ($r.Code -ne 0) { return $null }
    return ,@($r.Out -split "`r?`n" | ForEach-Object { $_.Trim() } | Where-Object { $_ -and $_ -ne './' -and $_ -ne '../' })
}

# Pushes one file to $remote (a temporary name) and checks it: tries again,
# then by way of the headset's Download folder, then from a copy in a plain
# folder on this PC. -Skippable: S stops it (the extras).
function Send-Part([string]$local, [string]$remote, [long]$size, [string]$md5, [switch]$Skippable) {
    $timeout = [int](120 + $size / 1MB * 4)
    $r = $null
    for ($attempt = 1; $attempt -le 2; $attempt++) {
        $r = AdbS @('push', $local, $remote) $timeout -Skippable:$Skippable
        if ($Skippable -and $script:ExtrasSkipped) { return $false }
        if ($r.Code -eq 0 -and (Test-Arrived $remote $size $md5)) { return $true }
        Write-Detail "push to $remote attempt $attempt failed"
        Start-Sleep -Seconds 2
    }
    $tmp = '/sdcard/Download/dxx-reality-setup.tmp'
    $r = AdbS @('push', $local, $tmp) $timeout -Skippable:$Skippable
    if ($r.Code -eq 0 -and -not $script:ExtrasSkipped) {
        [void](Shell "cp '$tmp' '$remote'" $timeout)
        [void](Shell "rm -f '$tmp'" 30)
        if (Test-Arrived $remote $size $md5) { return $true }
    }
    [void](Shell "rm -f '$tmp'" 30)
    if ($Skippable -and $script:ExtrasSkipped) { return $false }
    $plainDir = Join-Path $env:ProgramData 'DXX-Reality-copy'
    try {
        New-Item -ItemType Directory -Path $plainDir -Force | Out-Null
        $plain = Join-Path $plainDir (Split-Path -Leaf $local)
        Copy-Item -LiteralPath $local -Destination $plain -Force -ErrorAction Stop
        $r = AdbS @('push', $plain, $remote) $timeout -Skippable:$Skippable
        Remove-Item -LiteralPath $plainDir -Recurse -Force -ErrorAction SilentlyContinue
        if ($r.Code -eq 0 -and (Test-Arrived $remote $size $md5)) { return $true }
    } catch {
        Write-Detail "plain copy: $($_.Exception.Message)"
    }
    if ($r -and ($r.Out + ' ' + $r.Err) -match 'No space|ENOSPC') { $script:OutOfSpace = $true }
    return $false
}

# After a failure while moving files into place: each file goes back as it
# was, each return checked. Returns $false (setup stops), saying plainly
# what couldn't go back.
function Undo-Send($done, $todo) {
    $allBack = $true
    foreach ($u in $done) {
        if ($u.HadOld) {
            [void](Shell "mv -f '$($u.Old)' '$($u.Remote)'" 60)
            $back = Get-RemoteFile $u.Remote
            $same = $back.Exists -and $back.Size -eq $u.OldSize -and (-not $u.OldMd5 -or $back.Md5 -eq $u.OldMd5)
            if (-not $same) {
                $allBack = $false
                Bad "  The previous $($u.Name) couldn't be put back. It is kept on the headset as $($u.Name).old, and setup uses it next time."
            }
        } else {
            # Nothing was there before: this run's copy comes out again, so the
            # game never has a mix of old and new files.
            [void](Shell "rm -f '$($u.Remote)'" 30)
        }
    }
    foreach ($u in $todo) { [void](Shell "rm -f '$($u.Part)'" 30) }
    if ($allBack) { Say '  The files on the headset are as they were before.' }
    return $false
}

# Copies files into the game's folder on the headset ($items: Local and
# Name). Each goes to a temporary name first and is checked; only when all
# have arrived are they moved into place, each old copy set aside as
# <name>.old until then and put back if anything fails. A <name>.old left by
# an earlier setup that stopped is kept as the copy to go back to, and every
# .old is removed only once all the files are in place and checked. Nothing
# else in the folder is touched.
function Send-Files($items, [switch]$Skippable) {
    $todo = @()
    foreach ($it in $items) {
        $size = (Get-Item -LiteralPath $it.Local).Length
        $md5 = Get-Md5 $it.Local
        $remote = "$($script:DeviceDir)/$($it.Name)"
        if (Test-Arrived $remote $size $md5) { Good "  $($it.Name) is already there."; continue }
        $todo += New-Object psobject -Property @{ Local = $it.Local; Name = $it.Name; Size = $size; Md5 = $md5; Remote = $remote; Part = "$remote.part"; Old = "$remote.old"; HadOld = $false; OldSize = -1; OldMd5 = '' }
    }
    foreach ($t in $todo) {
        Say ("  Copying {0} ({1:N1} MB) ..." -f $t.Name, ($t.Size / 1MB))
        if (-not (Send-Part $t.Local $t.Part $t.Size $t.Md5 -Skippable:$Skippable)) {
            foreach ($u in $todo) { [void](Shell "rm -f '$($u.Part)'" 30) }
            if (-not ($Skippable -and $script:ExtrasSkipped)) {
                Bad "  $($t.Name) could not be copied to the headset."
                if ($script:OutOfSpace) { Bad '  The headset is out of space. Free some, then run setup again.' }
            }
            return $false
        }
    }
    $done = @()
    foreach ($t in $todo) {
        $old = Get-RemoteFile $t.Old
        if ($old.Exists) {
            $t.HadOld = $true; $t.OldSize = $old.Size; $t.OldMd5 = $old.Md5
            Write-Detail "$($t.Name).old from an earlier setup: kept as the copy to go back to"
        } else {
            $live = Get-RemoteFile $t.Remote
            if ($live.Exists) {
                $mv = Shell "mv '$($t.Remote)' '$($t.Old)'" 60
                $aside = Get-RemoteFile $t.Old -SizeOnly
                if ($mv.Code -ne 0 -or -not $aside.Exists -or $aside.Size -ne $live.Size -or (Get-RemoteFile $t.Remote -SizeOnly).Exists) {
                    Bad "  The $($t.Name) already on the headset couldn't be set aside, so setup hasn't replaced it."
                    return (Undo-Send $done $todo)
                }
                $t.HadOld = $true; $t.OldSize = $live.Size; $t.OldMd5 = $live.Md5
            }
        }
        $done += $t
        $moved = ((Shell "mv -f '$($t.Part)' '$($t.Remote)'" 60).Code -eq 0) -and (Test-Arrived $t.Remote $t.Size $t.Md5)
        if (-not $moved) {
            Bad "  $($t.Name) could not be put in place."
            return (Undo-Send $done $todo)
        }
    }
    foreach ($it in $items) { [void](Shell "rm -f '$($script:DeviceDir)/$($it.Name).old'" 30) }
    foreach ($t in $todo) { Good "  $($t.Name) copied and checked." }
    return $true
}

# Has the game make its own folder on the headset: started once (it shows its
# missing-files message), then stopped.
function New-DeviceDirByApp {
    Write-Detail 'the game makes its own folder'
    [void](Shell 'input keyevent KEYCODE_WAKEUP' 10)
    [void](Shell "am start -n $($script:Activity)" 30)
    $made = $false
    for ($i = 0; $i -lt 20; $i++) {
        Start-Sleep -Seconds 1
        if (Test-DeviceDir) { $made = $true; break }
    }
    if ($made) { Start-Sleep -Seconds 3 }
    [void](Shell "am force-stop $($script:Package)" 20)
    return $made
}

# The game's folder on the headset, made by the game itself (the only way
# that gives it the right owner; setup never makes it). If the game doesn't
# start (the headset asleep), it is tried again, the player asked first to
# wake the headset.
function New-DeviceDir {
    $state = Get-DeviceDirState
    if ($state -eq 'exists') { return $true }
    if ($state -eq 'unknown') { Write-Detail "the game's folder: the headset didn't say" }
    Say "  Starting DXX-Reality once, so that it makes its folder on the headset. (If you're wearing the headset, it may say the game files are missing: they're copied next.)"
    for ($try = 1; $try -le 3; $try++) {
        if (New-DeviceDirByApp) { return $true }
        if ($try -eq 3) { break }
        Write-Detail "the game made no folder (try $try)"
        if (-not $Unattended) {
            Warn "  DXX-Reality didn't start; the headset may be asleep."
            Wait-Enter '  Put on the headset for a moment so that it wakes up, then press Enter'
        }
    }
    return $false
}

# --- Step 4: installing the app ------------------------------------------------------

function Get-InstalledApp {
    $r = Shell "pm list packages $($script:Package)" 30
    $installed = $false
    foreach ($line in ($r.Out -split "`r?`n")) { if ($line.Trim() -eq "package:$($script:Package)") { $installed = $true } }
    if (-not $installed) { return $null }
    $d = Shell "dumpsys package $($script:Package)" 30
    $app = New-Object psobject -Property @{ Name = ''; Code = 0 }
    if ($d.Out -match 'versionName=(\S+)') { $app.Name = $Matches[1] }
    if ($d.Out -match 'versionCode=(\d+)') { $app.Code = [long]$Matches[1] }
    return $app
}

function Get-InstallError([string]$text) {
    if ($text -match '(INSTALL_[A-Z_]+)') { return $Matches[1] }
    if ($text -match 'Failure \[([^\]:]+)') { return $Matches[1] }
    return ''
}

function Invoke-Install([string]$apk) {
    $r = AdbS @('install', '-r', $apk) 600
    $text = $r.Out + "`n" + $r.Err
    if ($r.Code -eq 0 -and $text -match 'Success') { return 'ok' }
    $e = Get-InstallError $text
    if ($e) { return $e }
    # Something else (a broken connection, an old headset): the other ways.
    Write-Detail 'install: trying without streaming'
    $r = AdbS @('install', '-r', '--no-streaming', $apk) 600
    $text = $r.Out + "`n" + $r.Err
    if ($r.Code -eq 0 -and $text -match 'Success') { return 'ok' }
    $e = Get-InstallError $text
    if ($e) { return $e }
    Write-Detail 'install: trying by way of the headset'
    $tmp = '/data/local/tmp/dxx-reality.apk'
    $r = AdbS @('push', $apk, $tmp) 600
    if ($r.Code -eq 0) {
        $r = Shell "pm install -r $tmp" 600
        [void](Shell "rm -f $tmp" 30)
        $text = $r.Out + "`n" + $r.Err
        if ($text -match 'Success') { return 'ok' }
        $e = Get-InstallError $text
        if ($e) { return $e }
    }
    return 'unknown'
}

# True if the installed app is this setup's APK, file for file.
function Test-SameApk([string]$apk) {
    $path = ((Shell "pm path $($script:Package)" 30).Out -split "`r?`n" | Where-Object { $_ -match '^package:(.+base\.apk)\s*$' } | Select-Object -First 1)
    if (-not $path) { return $false }
    $path = ($path -replace '^package:', '').Trim()
    $m = Shell "md5sum '$path'" 120
    if ($m.Code -ne 0 -or $m.Out -notmatch '^([0-9a-fA-F]{32})') { Write-Detail 'installed APK: no MD5; reinstalled'; return $false }
    return ($Matches[1].ToLowerInvariant() -eq (Get-Md5 $apk))
}

function Install-App {
    Step 4 'Install DXX-Reality'
    $apk = Join-Path $script:Here $script:App.apk
    if (-not $script:App.apk -or -not (Test-Path -LiteralPath $apk)) {
        Bad "The app (the .apk file) is missing from setup's files folder. Download the setup zip again and extract all of it."
        Exit-Setup 1
    }
    $installed = Get-InstalledApp
    $want = [long]$script:App.versionCode
    if ($installed -and $want -gt 0 -and $installed.Code -eq $want -and (Test-SameApk $apk)) {
        Good "DXX-Reality $($installed.Name) is already installed."
        return
    }
    if ($installed) {
        Say "Updating DXX-Reality $($installed.Name) to $($script:App.version). An update keeps your pilots and saved games."
    } else {
        $mb = [Math]::Round((Get-Item -LiteralPath $apk).Length / 1MB)
        Say "Installing DXX-Reality $($script:App.version) ($mb MB). This takes up to a minute..."
    }
    $result = Invoke-Install $apk
    if ($result -eq 'INSTALL_FAILED_UPDATE_INCOMPATIBLE' -or $result -eq 'INSTALL_FAILED_SHARED_USER_INCOMPATIBLE') {
        Bad 'A copy of DXX-Reality from somewhere else is on the headset (signed differently, perhaps one built from the source code), and this one cannot install over it.'
        Say "Setup leaves it as it is: replacing it means uninstalling it, which deletes its pilots, saved games and settings. To replace it yourself, see ""Another copy of DXX-Reality"" in README.txt."
        Exit-Setup 1
    }
    switch ($result) {
        'ok' { }
        'INSTALL_FAILED_VERSION_DOWNGRADE' {
            Good "A newer DXX-Reality ($($installed.Name)) is already installed; setup keeps it."
            return
        }
        'INSTALL_FAILED_INSUFFICIENT_STORAGE' {
            Bad 'The headset is out of space for the app. Free some space (uninstall something you no longer play), then run setup again.'
            Exit-Setup 1
        }
        { $_ -eq 'INSTALL_FAILED_OLDER_SDK' -or $_ -eq 'INSTALL_FAILED_NO_MATCHING_ABIS' } {
            Bad "This headset's software is too old for DXX-Reality. Update it (Settings, then System, then Software update), then run setup again."
            Exit-Setup 1
        }
        default {
            Bad "The app couldn't be installed ($result)."
            Say 'Unplug the headset and plug it back in, then run setup again.'
            Exit-Setup 1
        }
    }
    $after = Get-InstalledApp
    if (-not $after) {
        Bad "The headset says the install worked, but DXX-Reality isn't there."
        Exit-Setup 1
    }
    Good "DXX-Reality $($after.Name) is installed."
}

# --- Step 5: the game files and the packs ----------------------------------------------

function Test-PackFile($pack, [string]$path) {
    # 'exact' for the known file, 'other' for another good version, '' if not one.
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    if ((Get-Sha256 $path) -eq $pack.sha256) { return 'exact' }
    try {
        Add-Type -AssemblyName System.IO.Compression.FileSystem -ErrorAction Stop
        $z = [IO.Compression.ZipFile]::OpenRead($path)
        $names = @($z.Entries | ForEach-Object { $_.FullName.ToLowerInvariant() })
        $z.Dispose()
        foreach ($e in $pack.entries) { if ($names -notcontains $e) { return '' } }
        return 'other'
    } catch {
        return ''
    }
}

# A good copy of a pack already on this PC (found beside the game or in the
# searched folders), or $null.
function Find-LocalPack($pack) {
    foreach ($p in @($script:FoundPacks)) {
        if ((Split-Path -Leaf $p) -ne $pack.name) { continue }
        $kind = Test-PackFile $pack $p
        if ($kind) {
            Write-Detail "pack $($pack.name): $kind copy at $p"
            return $p
        }
    }
    return $null
}

# The extras' downloads take at most 30 minutes in all (DXX-Rebirth's site
# can be slow: about 7 minutes for its add-ons in a test in December 2026).
$script:ExtrasClock = $null
function Get-ExtrasSeconds([int]$want) {
    if (-not $script:ExtrasClock) { return $want }
    $left = 1800 - [int]$script:ExtrasClock.Elapsed.TotalSeconds
    if ($left -lt $want) { return [Math]::Max(0, $left) }
    return $want
}

function Get-PackDir {
    $dir = Join-Path $script:Work 'packs'
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    return $dir
}

# DXX-Rebirth's own download, the zip of all its Descent 1 add-ons: setup
# keeps the packs it needs from it (checked by fingerprint) and deletes the
# rest. Get-Pack then finds them.
function Get-PacksFromRebirth($packs) {
    $dir = Get-PackDir
    $need = @($packs | Where-Object { -not (Find-LocalPack $_) -and (Test-PackFile $_ (Join-Path $dir $_.name)) -ne 'exact' })
    if ($need.Count -eq 0) { return }
    $budget = Get-ExtrasSeconds 1800
    if ($budget -le 0) { return }
    Say ("  Downloading DXX-Rebirth's add-ons ({0:N0} MB) from dxx-rebirth.com; setup keeps the packs it needs ..." -f ($RebirthAddons.size / 1MB))
    $zip = Join-Path $dir 'd1x-rebirth_addons.zip'
    if (-not (Get-Download $RebirthAddons.url $zip $budget $RebirthAddons.size -Skippable)) {
        Write-Detail 'DXX-Rebirth add-ons: not downloaded'
        return
    }
    try {
        Add-Type -AssemblyName System.IO.Compression.FileSystem -ErrorAction Stop
        $z = [IO.Compression.ZipFile]::OpenRead($zip)
        try {
            foreach ($pack in $need) {
                $entry = $z.Entries | Where-Object { $_.Name -eq $pack.name } | Select-Object -First 1
                if (-not $entry) { Write-Detail "DXX-Rebirth add-ons: no $($pack.name) in them"; continue }
                $part = Join-Path $dir ($pack.name + '.part')
                [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $part, $true)
                if ((Get-Sha256 $part) -eq $pack.sha256) {
                    Move-Item -LiteralPath $part -Destination (Join-Path $dir $pack.name) -Force
                    Write-Detail "pack $($pack.name) from DXX-Rebirth's add-ons"
                } else {
                    Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue
                    Write-Detail "DXX-Rebirth add-ons: $($pack.name) has a different fingerprint"
                }
            }
        } finally {
            $z.Dispose()
        }
    } catch {
        Write-Detail "DXX-Rebirth add-ons: $($_.Exception.Message)"
    }
    Remove-Item -LiteralPath $zip -Force -ErrorAction SilentlyContinue
}

# A good copy of a pack on this PC: found there, kept from DXX-Rebirth's
# add-ons, or downloaded from the Internet Archive (each address given at
# most $seconds); $null if none.
function Get-Pack($pack, [int]$seconds = 600) {
    $local = Find-LocalPack $pack
    if ($local) {
        Say "  Found $($pack.name) on this PC."
        return $local
    }
    $dir = Get-PackDir
    $kept = Join-Path $dir $pack.name
    if ((Test-PackFile $pack $kept) -eq 'exact') { return $kept }
    if ($script:ExtrasSkipped) { return $null }
    $mb = [Math]::Round($pack.size / 1MB, 1)
    Say "  Downloading $($pack.name) ($mb MB) from the Internet Archive's copy of DXX-Rebirth's site ..."
    $part = $kept + '.part'
    foreach ($url in $pack.urls) {
        if ($script:ExtrasSkipped) { break }
        $budget = Get-ExtrasSeconds $seconds
        if ($budget -le 0) { Write-Detail 'the extras took too long: given up'; break }
        if (Get-Download $url $part $budget $pack.size -Skippable) {
            if ((Get-Sha256 $part) -eq $pack.sha256) {
                Remove-Item -LiteralPath $kept -Force -ErrorAction SilentlyContinue
                Move-Item -LiteralPath $part -Destination $kept -Force
                Write-Detail "pack $($pack.name) from $url"
                return $kept
            }
            Write-Detail "pack $($pack.name) from $url : wrong fingerprint"
        }
    }
    Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue
    return $null
}

$script:Sent = [ordered]@{}

function Copy-GameFiles {
    Step 5 'Copy the game files'
    if (-not (New-DeviceDir)) {
        Bad "DXX-Reality didn't start on the headset to make its folder."
        Say 'Put on the headset, check that it is awake and that the cable is in, then run setup again.'
        Exit-Setup 1
    }
    # Different game files already there, and the chosen copy unverified: the
    # player decides.
    $copyGame = $true
    if ($script:SharewareOnly) {
        # (Build 151) No game files to copy: the game downloads the shareware.
        # Any already on the headset (a full copy) stay as they are.
        $copyGame = $false
    } elseif (-not $script:Game.Checked) {
        $there = Get-RemoteFile "$($script:DeviceDir)/descent.hog"
        if ($there.Exists -and $there.Md5 -and $there.Md5 -ne (Get-Md5 $script:Game.Hog)) {
            Warn "The headset already has other Descent game files, and setup doesn't recognize the copy you chose."
            $copyGame = Ask-YesNo 'Replace the game files on the headset with the ones you chose?' $false
        }
    }
    if ($copyGame) {
        # (Build 152; playtest, December 20) Moving up from the free shareware:
        # its saved games (pilot.wg0 to .wg9, beside the full game's .sg0 to
        # .sg9) stay with it, so say so before the full game goes in.
        # Only when the full game isn't there yet (not again at each update).
        $names = Get-DeviceDirNames
        if ($names -and -not (@($names) -contains 'descent.hog') -and @($names | Where-Object { $_ -match '\.wg[0-9a-f]$' }).Count -gt 0) {
            Warn "Note: saved games from the free shareware can't be loaded in the full game, which has its own levels. Your pilots, settings and the levels you reached carry over: in New Game you can start at the furthest level you reached."
        }
        $ok = Send-Files @(@{ Local = $script:Game.Hog; Name = 'descent.hog' }, @{ Local = $script:Game.Pig; Name = 'descent.pig' })
        if (-not $ok) {
            Say 'Unplug the headset and plug it back in, then run setup again.'
            Exit-Setup 1
        }
        $script:Sent['descent.hog'] = $script:Game.Hog
        $script:Sent['descent.pig'] = $script:Game.Pig
    } elseif (-not $script:SharewareOnly) {
        Say '  Kept the game files already on the headset.'
    }
    if ($NoPacks) { return }

    # The extras. Any copy already on the headset is left as it is.
    Write-Host ''
    $missing = @()
    foreach ($pack in $script:Packs) {
        if ((Get-RemoteFile "$($script:DeviceDir)/$($pack.name)").Exists) {
            Good "  $($pack.name) is already on the headset."
        } else {
            $missing += $pack
        }
    }
    if ($missing.Count -eq 0) { return }
    Say 'Optional extras from DXX-Rebirth, which setup can add:'
    foreach ($pack in $missing) { Say ("  - {0}, {1}" -f $pack.title, $pack.credit) }
    Say 'These are strongly recommended for the best playing experience. Without them, DXX-Reality plays its own synthesized music, and shows the original low-resolution menus and briefings.'
    $dir = Get-PackDir
    $download = @($missing | Where-Object { -not (Find-LocalPack $_) -and (Test-PackFile $_ (Join-Path $dir $_.name)) -ne 'exact' })
    $question = 'Add them'
    if ($missing.Count -eq 1) { $question = 'Add it' }
    if ($download.Count -gt 0) {
        # DXX-Rebirth's zip (about 150 MB) only for a large pack (the music);
        # the small ones alone are their own size (the high-resolution pack,
        # 1.4 MB).
        if (@($download | Where-Object { $_.size -ge 10MB }).Count -gt 0) {
            $question += (' (about {0:N0} MB to download, which takes a few minutes)' -f ($RebirthAddons.size / 1MB))
        } else {
            $mb = 0.0
            foreach ($pack in $download) { $mb += $pack.size / 1MB }
            $question += (' (about {0:N1} MB to download)' -f $mb)
        }
    }
    if (-not (Ask-YesNo ($question + '?') $true)) { return }
    Say '  (DXX-Reality is already set up: these are extras. Press S at any time to skip them.)' 'DarkGray'
    $script:ExtrasClock = [Diagnostics.Stopwatch]::StartNew()
    # The small packs first, each on its own (the high-resolution pack, 1.4
    # MB from the Internet Archive's copy: seconds), so the menus don't wait
    # behind DXX-Rebirth's 150 MB zip and arrive even when that site is down
    # or the music is skipped. One not got this way comes from the zip below.
    $rest = @()
    foreach ($pack in $missing) {
        if ($script:ExtrasSkipped) { break }
        if ($pack.size -ge 10MB) { $rest += $pack; continue }
        $local = Get-Pack $pack 120
        if ($script:ExtrasSkipped) { break }
        if ($local -and (Send-Files @(@{ Local = $local; Name = $pack.name }) -Skippable)) {
            $script:Sent[$pack.name] = $local
        } elseif (-not $script:ExtrasSkipped) {
            $rest += $pack
        }
    }
    if (-not $script:ExtrasSkipped -and $rest.Count -gt 0) {
        # Only small packs left to download (the Internet Archive failed, and
        # the music isn't wanted or is there): the zip is far more than the
        # size asked about, so it is asked about first (review of run 18).
        # Said no: those packs are left for another time.
        $toFetch = @($rest | Where-Object { -not (Find-LocalPack $_) -and (Test-PackFile $_ (Join-Path $dir $_.name)) -ne 'exact' })
        if ($toFetch.Count -gt 0 -and @($toFetch | Where-Object { $_.size -ge 10MB }).Count -eq 0) {
            $names = ($toFetch | ForEach-Object { $_.name }) -join ', '
            $ask = ("  The Internet Archive didn't give {0}. Get it from DXX-Rebirth's add-ons instead (about {1:N0} MB to download, which takes a few minutes)?" -f $names, ($RebirthAddons.size / 1MB))
            if (-not (Ask-YesNo $ask $true)) {
                foreach ($pack in $toFetch) { Warn "  Couldn't get $($pack.name) right now; DXX-Reality works without it. Run setup again later to add it." }
                $rest = @($rest | Where-Object { $toFetch -notcontains $_ })
            }
        }
    }
    if (-not $script:ExtrasSkipped -and $rest.Count -gt 0) {
        Get-PacksFromRebirth $rest
        foreach ($pack in $rest) {
            $local = Get-Pack $pack
            if ($script:ExtrasSkipped) { break }
            if (-not $local) {
                Warn "  Couldn't get $($pack.name) right now; DXX-Reality works without it. Run setup again later to add it."
                continue
            }
            if (Send-Files @(@{ Local = $local; Name = $pack.name }) -Skippable) {
                $script:Sent[$pack.name] = $local
            } elseif (-not $script:ExtrasSkipped) {
                Warn "  DXX-Reality works without $($pack.name); run setup again later to add it."
            }
        }
    }
    if ($script:ExtrasSkipped) { Warn '  Skipped the extras. Run setup again any time to add them.' }
    # The packs this run added: noted for the game (extras-added.txt in its
    # folder), which then uses them from its next start, whatever was chosen
    # before (the high-resolution menus and fonts, the recorded music), and
    # deletes the note (playtest: extras a player gets become the new
    # default at the next play). A note still on the headset (an earlier run
    # whose game wasn't started since) is kept in it: only the packs' own
    # names, each once.
    $added = @($script:Packs | Where-Object { $script:Sent.Contains($_.name) } | ForEach-Object { $_.name })
    if ($added.Count -gt 0) {
        $note = Join-Path $script:Work $ExtrasNoteName
        try {
            try {
                $earlier = Shell "cat '$($script:DeviceDir)/$ExtrasNoteName'" 20 -Quiet
                if ($earlier.Code -eq 0) {
                    $pending = @([string]$earlier.Out -split "`r?`n" | ForEach-Object { $_.Trim().ToLowerInvariant() })
                    $kept = @($script:Packs | Where-Object { $pending -contains $_.name -and $added -notcontains $_.name } | ForEach-Object { $_.name })
                    if ($kept.Count -gt 0) {
                        Write-Detail "an earlier note still on the headset: $($kept -join ', ') kept in it"
                        $added = @($script:Packs | Where-Object { $added -contains $_.name -or $kept -contains $_.name } | ForEach-Object { $_.name })
                    }
                }
            } catch {
                Write-Detail "the earlier note couldn't be read: $($_.Exception.Message)"
            }
            [IO.File]::WriteAllText($note, (($added -join "`n") + "`n"), [Text.Encoding]::ASCII)
            if (Send-Part $note "$($script:DeviceDir)/$ExtrasNoteName" (Get-Item -LiteralPath $note).Length (Get-Md5 $note)) {
                Write-Detail "noted for the game: $($added -join ', ')"
                Say '  DXX-Reality will use them from its next start.'
            } else {
                Write-Detail "$ExtrasNoteName : not copied"
                Say "  To use them, choose them in DXX-Reality's Graphics and Sound menus."
            }
        } catch {
            Write-Detail "$ExtrasNoteName : $($_.Exception.Message)"
            Say "  To use them, choose them in DXX-Reality's Graphics and Sound menus."
        }
    }
}

# --- Step 6: checking --------------------------------------------------------------

# The launch log's lines, @() if there is none, or $null if it can't be read.
function Get-LaunchLog {
    $r = Shell "cat '$($script:DeviceDir)/launches.log'" 20 -Quiet
    if ($r.Code -ne 0) {
        if (($r.Out + $r.Err) -match 'No such file') { return ,@() }
        return $null
    }
    return ,@($r.Out -split "`r?`n" | Where-Object { $_.Trim() })
}

# The index of the last launch line, or -1.
function Find-LastLaunch($lines) {
    for ($k = $lines.Count - 1; $k -ge 0; $k--) { if ($lines[$k] -match 'launch:') { return $k } }
    return -1
}

# Starts the game and follows its launch log (a new launch line, told apart
# from the last one by its time and process): shown (its first frame shown in
# the headset), started (it started with the game files; the headset may not
# be on), files (it says the game files are missing), unknown (no new launch
# seen, though it may be running) or notstarted.
function Test-Launch {
    $script:LaunchFilesReason = ''
    [void](Shell "am force-stop $($script:Package)" 20)
    $before = Get-LaunchLog
    if ($null -eq $before) { Start-Sleep -Seconds 1; $before = Get-LaunchLog }
    # Unread, an old launch could pass for this one: the log isn't used.
    $useLog = ($null -ne $before)
    $lastBefore = ''
    if ($before) {
        $k = Find-LastLaunch $before
        if ($k -ge 0) { $lastBefore = $before[$k] }
    }
    [void](Shell 'input keyevent KEYCODE_WAKEUP' 10)
    [void](Shell "am start -n $($script:Activity)" 30)
    $state = 'unknown'
    for ($i = 0; $i -lt 30; $i++) {
        Start-Sleep -Seconds 1
        if (-not $useLog) {
            if ($i -ge 10) { break }
            continue
        }
        $lines = Get-LaunchLog
        if ($null -eq $lines) { continue }
        $k = Find-LastLaunch $lines
        if ($k -lt 0 -or $lines[$k] -eq $lastBefore) { continue }
        $launch = $lines[$k]
        $after = ''
        if ($k + 1 -lt $lines.Count) { $after = $lines[($k + 1)..($lines.Count - 1)] -join "`n" }
        if ($launch -match 'game files:') {
            Write-Detail "launch: $launch"
            # (Build 151) No game files at all: the game's welcome, offering the shareware.
            if ($launch -match 'shareware offered') { return 'welcome' }
            # (Build 159) What the game said, for the message (for example
            # "descent.pig is missing").
            if ($launch -match 'game files: (.+?); the message shown') { $script:LaunchFilesReason = $Matches[1] }
            return 'files'
        }
        if ($launch -match 'fresh process') {
            $state = 'started'
            if ($after -match 'first frame shown') { Write-Detail "launch: $launch / first frame shown"; return 'shown' }
        }
    }
    if ($state -eq 'started') { return 'started' }
    if ((Shell "pidof $($script:Package)" 10).Out.Trim()) { return 'unknown' }
    return 'notstarted'
}

# The game's own logs, which its start can leave in its folder.
$GameLogNames = @('launches.log', 'dxx-reality.log', 'dxx-reality-previous.log')

# The names in the game's folder if every one is a file this run copied (or
# its temporary copy) or one of the game's own logs: no other file, no
# hidden one, no folder. $null otherwise, or if the folder can't be read.
function Get-SetupOnlyFiles {
    $names = Get-DeviceDirNames
    if ($null -eq $names) { return $null }
    foreach ($n in $names) {
        $ours = $script:Sent.Contains($n) -or ($GameLogNames -contains $n) -or ($n -eq $ExtrasNoteName)
        if (-not $ours -and $n -match '^(.+)\.part$') { $ours = $script:Sent.Contains($Matches[1]) }
        if (-not $ours) { Write-Detail "the game's folder holds $n"; return $null }
    }
    return ,$names
}

# True if the game's folder belongs to another user than the game (made by
# the connection, not the game), so the game can't use it.
function Test-ForeignOwner {
    $d = Shell "dumpsys package $($script:Package)" 30 -Quiet
    if ($d.Out -notmatch 'userId=(\d+)') { return $false }
    $app = [long]$Matches[1]
    $o = (Shell "stat -c %u '$($script:DeviceDir)'" 20).Out.Trim()
    if ($o -notmatch '^\d+$') { return $false }
    Write-Detail "the game's folder belongs to $o; the game is $app"
    return ([long]$o -ne $app)
}

# The game can't use its folder (something other than the game made it). If
# the folder holds only the files setup just copied and the game's own logs,
# then with the player's yes (no by default) setup deletes those files one by
# one, removes the then-empty folder (and the app's folder above it, if
# that is empty too), has the game make its folder again and copies the
# files again. A folder that isn't empty is never removed.
function Repair-DeviceDir {
    [void](Shell "am force-stop $($script:Package)" 20)
    $files = Get-SetupOnlyFiles
    if ($null -eq $files) { return $false }
    Warn "The game can't use its folder on the headset (it wasn't made by the game). The folder holds only the files setup just copied and the game's own logs, nothing of yours."
    Say 'Setup can delete those files and the empty folder, have the game make its folder again, and copy the files again.'
    $yes = $false
    if ($Unattended) { $yes = [bool]$TestAllowRepair; Say "Do that now? (unattended: $yes)" }
    else { $yes = Ask-YesNo 'Do that now?' $false }
    if (-not $yes) { return $false }
    foreach ($n in $files) { [void](Shell "rm -f '$($script:DeviceDir)/$n'" 30) }
    if ((Shell "rmdir '$($script:DeviceDir)'" 20).Code -ne 0) {
        Bad "  The folder couldn't be removed (it isn't empty); setup has left it."
        return $false
    }
    $above = Get-DeviceDirNames $script:DevicePackageDir
    if ($null -ne $above -and $above.Count -eq 0) { [void](Shell "rmdir '$($script:DevicePackageDir)'" 20) }
    if (-not (New-DeviceDir)) { Bad "  DXX-Reality didn't make its folder again."; return $false }
    if (Test-ForeignOwner) { Bad "  The new folder still isn't the game's."; return $false }
    $items = @()
    foreach ($name in @($script:Sent.Keys)) { $items += @{ Local = $script:Sent[$name]; Name = $name } }
    return (Send-Files $items)
}

function Test-Install {
    Step 6 'Check'
    $listing = Shell "ls -l '$($script:DeviceDir)'" 20
    $allThere = $true
    foreach ($name in @($script:Sent.Keys)) {
        $size = (Get-Item -LiteralPath $script:Sent[$name]).Length
        $f = Get-RemoteFile "$($script:DeviceDir)/$name"
        if ($f.Exists -and $f.Size -eq $size) { Good "  $name is on the headset." }
        else { Bad "  $name is missing from the headset."; $allThere = $false }
    }
    if (-not $allThere) {
        Say 'Run setup again to copy it.'
        Exit-Setup 1
    }
    Write-Host ''
    Say 'Setup can start DXX-Reality now to check that it runs. Put on your headset first if you want to play straight away.'
    if (-not (Ask-YesNo 'Start DXX-Reality now?' $true)) { return }
    $result = Test-Launch
    Write-Detail "launch check: $result"
    # (Build 159, a review of Release build run 35) Whether this run copied
    # both game files (and checked them above).
    $sentGame = $script:Sent.Contains('descent.hog') -and $script:Sent.Contains('descent.pig')
    # The folder's repair, and the advice to uninstall if it can't be done,
    # only when the folder is shown not to be the game's. Until build 158
    # any "game files missing" led there: on the free route with a player's
    # half-copied files, say, setup then advised uninstalling, which would
    # cost their pilots and saves.
    $foreign = $false
    if ($result -eq 'unknown' -or $result -eq 'files' -or ($result -eq 'welcome' -and $sentGame)) { $foreign = Test-ForeignOwner }
    Write-Detail "the game's folder not the game's: $foreign"
    if ($foreign) {
        if (Repair-DeviceDir) {
            $result = Test-Launch
            Write-Detail "launch check after the folder was made again: $result"
        } else {
            Bad "DXX-Reality can't use its folder on the headset, so it can't find the game files setup copied there."
            Say "To fix it: uninstall DXX-Reality from the headset, which removes that folder (first copy anything you want to keep from Android/data/$($script:Package)/files/), then run setup again. The game then makes its folder itself."
            Exit-Setup 1
        }
    }
    switch ($result) {
        'shown' { Good 'DXX-Reality is running in your headset.' }
        'welcome' {
            if ($sentGame) {
                # (Build 159) Setup copied and checked both files, yet the
                # game found none: installed, but the full game not confirmed.
                Bad "DXX-Reality is installed, but it didn't find the game files setup copied and checked: it's offering the free shareware instead, so the full game isn't confirmed."
                Say "Run setup again. If the same happens, double-click ""Save logs for a bug report"" (with the headset connected) and email the zip to $BugEmail."
                Exit-Setup 1
            }
            if ($script:SharewareOnly) { Good 'DXX-Reality is waiting in your headset: choose "Download and play free" there. The headset needs to be online.' }
            else { Warn 'DXX-Reality is offering the free shareware in your headset, which means it found no game files there. Run setup again to copy your game files.' }
        }
        'started' { Good 'DXX-Reality started with your game files. Put on your headset to check that it runs.' }
        'notstarted' { Warn "Couldn't confirm that DXX-Reality started; the headset may be asleep. Put it on and start DXX-Reality yourself (see below)." }
        'files' {
            $why = ''
            if ($script:LaunchFilesReason) { $why = " ($($script:LaunchFilesReason))" }
            if ($sentGame) {
                Bad "The game says it can't find its files on the headset$why, though setup copied and checked them. Setup hasn't changed anything else."
                Exit-Setup 1
            }
            # (Build 159) Game files on the headset that this run didn't copy
            # are incomplete (one of the two, or a damaged one): setup
            # changes nothing, and says how to go on without losing anything.
            Bad "DXX-Reality couldn't read both Descent files in its folder on the headset$why. Setup hasn't changed anything there."
            if ($script:SharewareOnly) {
                Say "To play the full game, run setup again with your full copy of Descent: it copies both files. To play the free shareware instead, move the incomplete game files (descent.hog, descent.pig) out of the game's folder on the headset, Android/data/$($script:Package)/files/, to a backup on your PC. Leave the shareware folder, your pilots and your saved games where they are."
            } else {
                Say 'Run setup again and let it replace the game files on the headset with your copy of Descent.'
            }
            Exit-Setup 1
        }
        default { Warn "DXX-Reality is installed, but setup couldn't confirm that it started. Please check it in your headset (see below)." }
    }
}

function Show-Done {
    Write-Host ''
    Write-Host ('=' * [Math]::Min(60, (Get-Width))) -ForegroundColor Green
    Good 'DXX-Reality is installed.'
    if ($script:SharewareOnly) {
        Say 'If you see the welcome screen when you start it in the headset, choose "Download and play free" to get the free shareware (the headset needs to be online). For the full game, run setup again with your own copy of Descent: your pilots carry over.'
    }
    Say 'To play: in your headset, open Library and look for Unknown Sources, either in Menu or as a tab. Select DXX-Reality. Note that the game app will not appear directly in your app Library but will be listed under Unknown Sources - this is typical for sideloaded games.'
    Say 'Running setup again updates DXX-Reality and keeps your pilots and saved games. Uninstalling DXX-Reality from the headset deletes them.'
    Say "Help: $WebSite. If something goes wrong, double-click ""Save logs for a bug report"" (with the headset connected), look through the zip it makes, and email it to $BugEmail."
    Write-Host ('=' * [Math]::Min(60, (Get-Width))) -ForegroundColor Green
}

# --- Saving logs for a bug report -----------------------------------------------------

$script:SeenSerials = @()
$script:InReport = $false

# Report text with what could identify the player taken out: the Windows user
# name and folders, the PC's name, and device serial numbers.
function Protect-Text([string]$text) {
    if (-not $text) { return $text }
    foreach ($pair in @(@($env:USERPROFILE, '%USERPROFILE%'), @($env:OneDrive, '%OneDrive%'))) {
        if ($pair[0]) { $text = [regex]::Replace($text, [regex]::Escape($pair[0]), $pair[1], 'IgnoreCase') }
    }
    foreach ($pair in @(@($env:USERNAME, '<user>'), @($env:COMPUTERNAME, '<pc>'))) {
        if ($pair[0] -and $pair[0].Length -ge 3) { $text = [regex]::Replace($text, '\b' + [regex]::Escape($pair[0]) + '\b', $pair[1], 'IgnoreCase') }
    }
    foreach ($serial in $script:SeenSerials) {
        if ($serial -and $serial.Length -ge 4) { $text = $text.Replace($serial, '<device>') }
    }
    $text = [regex]::Replace($text, '(adb(\.exe)?"?\s+-s\s+)\S+', '$1<device>')
    $text = [regex]::Replace($text, '(?m)^\S+(\s+(device|unauthorized|offline|authorizing|connecting|no permissions)\b)', '<device>$1')
    $text = [regex]::Replace($text, '(headset )\S+(: model)', '$1<device>$2')
    return $text
}

# A system log's lines with each message that a process repeated more than
# $Most times (the same text after the date, time, process and thread
# numbers) kept the first $Most times; after the last kept, a line saying
# how many more were left out and when the last was. (A game that wrote the
# same error every frame as it ended filled the log's 5,000 lines with it,
# pushing out what came before.) Lines not in logcat's form are kept.
function Compress-RepeatedLines([string[]]$Lines, [int]$Most) {
    $form = '^(\S+\s+\S+)\s+(\d+)\s+\d+\s+(.*)$'
    $count = New-Object 'System.Collections.Generic.Dictionary[string,int]'
    $last = New-Object 'System.Collections.Generic.Dictionary[string,string]'
    foreach ($line in $Lines) {
        if ($line -match $form) {
            $key = $Matches[2] + ' ' + $Matches[3]
            if ($count.ContainsKey($key)) { $count[$key] = $count[$key] + 1 } else { $count[$key] = 1 }
            $last[$key] = $Matches[1]
        }
    }
    $seen = New-Object 'System.Collections.Generic.Dictionary[string,int]'
    $out = New-Object System.Collections.Generic.List[string]
    foreach ($line in $Lines) {
        if ($line -match $form) {
            $key = $Matches[2] + ' ' + $Matches[3]
            if ($seen.ContainsKey($key)) { $seen[$key] = $seen[$key] + 1 } else { $seen[$key] = 1 }
            $n = $seen[$key]
            if ($n -le $Most) { $out.Add($line) }
            if ($n -eq $Most -and $count[$key] -gt $Most) {
                $out.Add("--- $($count[$key] - $Most) more like the line above left out, the last at $($last[$key]) ---")
            }
        } else {
            $out.Add($line)
        }
    }
    return ,$out.ToArray()
}

# The headset's system log, only: the lines of DXX-Reality's own processes,
# each known from the system's "Start proc <number>:<package>" line until
# the system says it ended or the number goes to another process; lines
# that name the package; and crash reports naming it. A line whose process
# can't be told for certain is left out. A message repeated over and over
# is kept 20 times, with a count of the rest.
function Get-GameSystemLog {
    $log = AdbS @('logcat', '-d', '-v', 'threadtime') 60 -Quiet
    if ($log.Code -ne 0) { return ,@() }
    $pkg = [regex]::Escape($script:Package)
    $named = "(?<![\w.])$pkg(?![\w.])"
    $ours = @{}
    $keep = New-Object System.Collections.Generic.List[string]
    $crashPid = ''
    foreach ($line in ($log.Out -split "`r?`n")) {
        if ($line -match 'Start proc (\d+):([^/\s]+)/') {
            $startPid = $Matches[1]
            $startName = $Matches[2]
            if ($startName -match "^$pkg(:\S+)?$") { $ours[$startPid] = $true } else { $ours.Remove($startPid) }
        }
        $linePid = ''
        if ($line -match '^\S+\s+\S+\s+(\d+)\s+\d+\s') { $linePid = $Matches[1] }
        if ($line -match ">>> $named") { $crashPid = $linePid }
        elseif ($crashPid -and $linePid -ne $crashPid) { $crashPid = '' }
        if (($linePid -and $ours.ContainsKey($linePid)) -or $line -match $named -or ($crashPid -and $linePid -eq $crashPid)) { $keep.Add($line) }
        if ($line -match "Process $pkg(:\S+)? \(pid (\d+)\) has died") { $ours.Remove($Matches[2]) }
        if ($line -match "Killing (\d+):$pkg") { $ours.Remove($Matches[1]) }
    }
    $lines = Compress-RepeatedLines ($keep.ToArray()) 20
    if ($lines.Count -gt 5000) { $lines = $lines[($lines.Count - 5000)..($lines.Count - 1)] }
    return ,$lines
}

# Gathers a bug report into a zip on the Desktop and returns its path ($null
# if none could be made). -AfterFailure: straight after setup stopped, with
# the connection it had (no waiting for a headset).
function New-BugReport([switch]$AfterFailure) {
    $script:InReport = $true
    $out = Join-Path $script:Work ('report-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
    New-Item -ItemType Directory -Path $out -Force | Out-Null
    $connected = $false
    if ($AfterFailure) {
        $connected = [bool]($script:Adb -and $script:Serial)
    } else {
        $haveAdb = Find-AnyAdb
        if ($haveAdb) {
            Start-AdbServer
            $connected = Connect-Headset -Quick
        } else {
            Warn "Couldn't get Google's adb, so only setup's own logs can be saved."
        }
    }
    $inventory = @()
    if ($connected) {
        Say 'Reading from the headset...'
        $got = @()
        foreach ($name in @('dxx-reality.log', 'dxx-reality-previous.log', 'launches.log', 'gamelog.txt', 'dxx-reality.ini', 'descent.cfg')) {
            $r = AdbS @('pull', "$($script:DeviceDir)/$name", (Join-Path $out $name)) 60 -Quiet
            if ($r.Code -eq 0) { $got += $name }
            # (Not there, or private to the game, as gamelog.txt and
            # descent.cfg are: a failed copy can leave an empty file.)
            else { Remove-Item -LiteralPath (Join-Path $out $name) -Force -ErrorAction SilentlyContinue }
        }
        if ($got.Count) { $inventory += "DXX-Reality's logs and settings from the headset (" + ($got -join ', ') + ')' }
        $info = @()
        $info += 'model: ' + (Shell 'getprop ro.product.model' 15).Out.Trim()
        $info += 'device: ' + (Shell 'getprop ro.product.device' 15).Out.Trim()
        $info += 'android: ' + (Shell 'getprop ro.build.version.release' 15).Out.Trim()
        $info += 'build: ' + (Shell 'getprop ro.build.display.id' 15).Out.Trim()
        $info += 'horizon os: ' + (Shell 'getprop ro.vros.build.version' 15).Out.Trim()
        $app = Get-InstalledApp
        if ($app) { $info += "dxx-reality: $($app.Name) ($($app.Code))" } else { $info += 'dxx-reality: not installed' }
        $info += ''
        $info += "the game's folder:"
        $info += (Shell "ls -l '$($script:DeviceDir)'" 20 -Quiet).Out
        $info += ''
        $info += 'storage:'
        $info += (Shell 'df -h /sdcard' 20 -Quiet).Out
        $info | Out-File -LiteralPath (Join-Path $out 'headset.txt') -Encoding utf8
        $inventory += "headset.txt: the headset's model and software version, DXX-Reality's version, the names of the files in its folder, free space"
        $lines = Get-GameSystemLog
        $lines | Out-File -LiteralPath (Join-Path $out 'system-log.txt') -Encoding utf8
        $inventory += "system-log.txt: the headset's system log, only the lines from DXX-Reality and its crashes (a message repeated over and over kept 20 times, with a count of the rest)"
    }
    Say "Setup's own logs list each step it took on this PC; your Windows user name, the PC's name and the headset's serial number are taken out of them."
    if (Ask-YesNo "Include setup's own logs?" $true) {
        Get-ChildItem -LiteralPath $script:LogDir -Filter '*.txt' -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTime -Descending | Select-Object -First 6 |
            ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $out ('setup-' + $_.Name)) -ErrorAction SilentlyContinue }
        $inventory += "setup-*.txt: setup's own logs"
    }
    # Every text in the report, with names and serial numbers taken out. A
    # file that can't be checked is left out; if it can't be removed either,
    # there is no report.
    $unchecked = @()
    foreach ($file in @(Get-ChildItem -LiteralPath $out -File -ErrorAction SilentlyContinue)) {
        $checked = $false
        try {
            $text = [IO.File]::ReadAllText($file.FullName)
            [IO.File]::WriteAllText($file.FullName, (Protect-Text $text), (New-Object System.Text.UTF8Encoding($false)))
            $checked = $true
        } catch {
            Write-Detail "report: $($file.Name): $($_.Exception.Message)"
        }
        if (-not $checked) {
            $unchecked += $file.Name
            Remove-Item -LiteralPath $file.FullName -Force -ErrorAction SilentlyContinue
            if (Test-Path -LiteralPath $file.FullName) {
                Bad "Couldn't check $($file.Name) for names and serial numbers, or leave it out, so no report was made."
                $script:InReport = $false
                return $null
            }
        }
    }
    if ($unchecked.Count) { $inventory += "Left out, because they couldn't be checked: " + ($unchecked -join ', ') }
    if (-not (Get-ChildItem -LiteralPath $out -File -ErrorAction SilentlyContinue)) {
        Warn 'There was nothing to put in a report.'
        $script:InReport = $false
        return $null
    }
    $desktop = [Environment]::GetFolderPath('Desktop')
    if (-not $desktop -or -not (Test-Path -LiteralPath $desktop)) { $desktop = $script:Work }
    $zip = Join-Path $desktop ('DXX-Reality logs ' + (Get-Date -Format 'yyyy-MM-dd HHmm') + '.zip')
    try {
        Compress-Archive -Path (Join-Path $out '*') -DestinationPath $zip -Force -ErrorAction Stop
    } catch {
        try {
            Add-Type -AssemblyName System.IO.Compression.FileSystem -ErrorAction Stop
            [IO.Compression.ZipFile]::CreateFromDirectory($out, $zip)
        } catch {
            Bad "Couldn't make the zip: $($_.Exception.Message)"
            Say "The files are in $out"
            $script:InReport = $false
            return $null
        }
    }
    Remove-Item -LiteralPath $out -Recurse -Force -ErrorAction SilentlyContinue
    Write-Host ''
    Good "Saved: $zip"
    Say 'It holds:'
    foreach ($i in $inventory) { Say "  - $i" }
    Say "Please look through it before sending it, then email it to $BugEmail with what happened and what you were doing at the time."
    if (-not $Unattended) { try { Start-Process explorer.exe -ArgumentList "/select,`"$zip`"" } catch { } }
    $script:InReport = $false
    return $zip
}

# Google's adb for the bug report and the screenshots: the one setup kept,
# else a new one from Google, else another program's (each checked as in
# step 2). True if one was found.
function Find-AnyAdb {
    if ($AdbPath -and (Test-Adb $AdbPath)) { $script:Adb = $AdbPath; return $true }
    $own = Join-Path $script:Work 'platform-tools\adb.exe'
    if (Test-Adb $own) { $script:Adb = $own; return $true }
    $new = Get-AdbFromGoogle
    if (Test-Adb $new) { $script:Adb = $new; return $true }
    foreach ($p in (Get-OtherAdbs)) { if (Test-Adb $p) { $script:Adb = $p; return $true } }
    return $false
}

# --- Copying screenshots ---------------------------------------------------------------

# Copies the screenshots taken in the game (with dev mode on, the left
# controller's menu button held for a second) from the game's folder on the
# headset, which Windows can't open, to Pictures\DXX-Reality screenshots.
# A screenshot counts as copied only when the file on the PC has the same MD5
# as the one on the headset. One already on the PC (the same MD5) isn't
# copied again; a different picture there under the same name is kept, and
# the new one gets a numbered name. Only screenshots checked on the PC may
# be deleted from the headset, and only with the player's yes (no by
# default); each deletion is checked.
function Copy-Screenshots {
    Write-Host ''
    Write-Host 'DXX-Reality: copy screenshots from the headset' -ForegroundColor Cyan
    Write-Host ('-' * [Math]::Min(60, (Get-Width))) -ForegroundColor DarkCyan
    Say "This copies the screenshots you took in DXX-Reality (with dev mode on, hold the left controller's menu button for a second) to your Pictures folder."
    if (-not (Find-AnyAdb)) {
        Bad "Couldn't get Google's adb, which this needs. Check the internet connection, then try again."
        Exit-Setup 1
    }
    Start-AdbServer
    if (-not (Connect-Headset -Quick)) {
        Say 'Connect the headset with the USB-C cable, then try again.'
        Exit-Setup 1
    }
    $remoteDir = "$($script:DeviceDir)/screenshots"
    # No folder: no screenshots taken yet. A folder that can't be read is
    # another matter.
    $list = Shell "ls -ap '$remoteDir'" 30
    if ($list.Code -ne 0) {
        if (($list.Out + $list.Err) -match 'No such file') {
            Say 'There are no screenshots from DXX-Reality on the headset.'
            Exit-Setup 0
        }
        Bad "Couldn't read the screenshots' folder on the headset."
        Say 'Unplug the headset and plug it back in, then try again.'
        Exit-Setup 1
    }
    $shots = @($list.Out -split "`r?`n" | ForEach-Object { $_.Trim() } | Where-Object { $_ -match '^shot-[\w-]+\.png$' } | Sort-Object)
    if ($shots.Count -eq 0) {
        Say 'There are no screenshots from DXX-Reality on the headset.'
        Exit-Setup 0
    }
    $pictures = [Environment]::GetFolderPath('MyPictures')
    if (-not $pictures) { $pictures = [Environment]::GetFolderPath('Desktop') }
    $dest = Join-Path $pictures 'DXX-Reality screenshots'
    try { New-Item -ItemType Directory -Path $dest -Force -ErrorAction Stop | Out-Null } catch {
        Bad "Couldn't make the folder $dest"
        Exit-Setup 1
    }
    Say ("{0} screenshot(s) on the headset. Copying them to {1} ..." -f $shots.Count, $dest)
    $checked = @()
    $failed = 0
    foreach ($name in $shots) {
        $remote = "$remoteDir/$name"
        $info = Get-RemoteFile $remote
        if (-not $info.Exists -or -not $info.Md5) {
            Bad "  $name couldn't be checked on the headset."
            $failed++
            continue
        }
        # Its name on the PC, or, if a different picture has it, the first
        # free numbered one; or the same picture already there.
        $base = [IO.Path]::GetFileNameWithoutExtension($name)
        $target = $null
        $already = ''
        for ($k = 1; $k -le 99; $k++) {
            $candidate = Join-Path $dest $name
            if ($k -gt 1) { $candidate = Join-Path $dest ('{0}-{1}.png' -f $base, $k) }
            if (-not (Test-Path -LiteralPath $candidate)) { $target = $candidate; break }
            if ((Test-Path -LiteralPath $candidate -PathType Leaf) -and (Get-Md5 $candidate) -eq $info.Md5) { $already = $candidate; break }
        }
        if ($already) {
            Write-Detail "$($name): already on the PC as $already"
            $checked += $name
            continue
        }
        if (-not $target) {
            Bad "  $name couldn't be copied: too many other pictures with its name in $dest."
            $failed++
            continue
        }
        $part = "$target.part"
        Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue
        $ok = $false
        $r = AdbS @('pull', $remote, $part) 300 -Quiet
        if ($r.Code -eq 0 -and (Test-Path -LiteralPath $part -PathType Leaf) -and (Get-Md5 $part) -eq $info.Md5) {
            try {
                if ($TestFailMove) { throw 'the move failed (test)' }
                # (No -Force: never over a file already there.)
                Move-Item -LiteralPath $part -Destination $target -ErrorAction Stop
                $ok = (Test-Path -LiteralPath $target -PathType Leaf) -and (Get-Md5 $target) -eq $info.Md5
            } catch {
                Write-Detail "$($name): $($_.Exception.Message)"
            }
        } else {
            Write-Detail "$($name): the copy didn't match the headset's (pull $($r.Code))"
        }
        Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue
        if ($ok) {
            Good ('  ' + (Split-Path -Leaf $target))
            $checked += $name
        } else {
            Bad "  $name couldn't be copied."
            $failed++
        }
    }
    if ($checked.Count -gt 0) {
        Say ("{0} screenshot(s) are in {1}." -f $checked.Count, $dest)
        $delete = $false
        if ($Unattended) {
            $delete = [bool]$TestDeleteShots
            Say "Delete the copied ones from the headset to free space? (unattended: $delete)"
        } else {
            $delete = Ask-YesNo 'Delete the copied ones from the headset to free space?' $false
        }
        if ($delete) {
            $kept = 0
            foreach ($name in $checked) {
                $remote = "$remoteDir/$name"
                [void](Shell "rm -f '$remote' '$($remote -replace '\.png$', '.txt')'" 30)
                $st = Shell "stat -c %s '$remote'" 20
                if (-not ($st.Code -ne 0 -and ($st.Out + $st.Err) -match 'No such file')) { $kept++ }
            }
            if ($kept -gt 0) {
                Bad ("  {0} couldn't be deleted from the headset; they're still there (and on this PC)." -f $kept)
                $failed++
            } else {
                Good '  Deleted from the headset.'
            }
        }
        if (-not $Unattended) { try { Start-Process explorer.exe -ArgumentList "`"$dest`"" } catch { } }
    }
    if ($failed -gt 0) {
        Say 'Unplug the headset and plug it back in, then run this again.'
        Exit-Setup 1
    }
    Exit-Setup 0
}

function Save-BugReport {
    Write-Host ''
    Write-Host 'DXX-Reality: save logs for a bug report' -ForegroundColor Cyan
    Write-Host ('-' * [Math]::Min(60, (Get-Width))) -ForegroundColor DarkCyan
    Say "This puts DXX-Reality's logs and settings from the headset, the headset's model and software version, and (if you want) setup's own logs into a zip on your Desktop. It tells you what's in it at the end."
    $zip = New-BugReport
    if ($zip) { Exit-Setup 0 }
    Exit-Setup 1
}

# --- Setup ---------------------------------------------------------------------------

try {
    try { $Host.UI.RawUI.WindowTitle = 'DXX-Reality setup' } catch { }
    Write-Detail ("setup {0} (app {1}, code {2}); PowerShell {3}; Windows {4}; from {5}" -f $mode, $script:App.version, $script:App.versionCode,
        $PSVersionTable.PSVersion, [Environment]::OSVersion.VersionString, $script:Here)
    if ($PSVersionTable.PSVersion.Major -lt 5) {
        Bad 'Setup needs Windows 10 or 11 (Windows PowerShell 5.1).'
        Exit-Setup 1
    }
    if ($SaveLogs) { Save-BugReport }
    if ($CopyScreenshots) { Copy-Screenshots }

    Write-Host ''
    Write-Host ("DXX-Reality {0} setup" -f $script:App.version) -ForegroundColor Cyan
    Write-Host ('=' * [Math]::Min(60, (Get-Width))) -ForegroundColor DarkCyan
    Say 'Setup puts DXX-Reality on your Meta Quest headset, with the game files from your own copy of Descent. It takes a few minutes. You need:'
    Say '  - your copy of Descent on this PC (from GOG or Steam, or your own disc), or none: without it, DXX-Reality can play the free 1994 shareware (the first 7 levels);'
    Say '  - the headset, with Developer Mode on ("Turn on Developer Mode" on dxx-reality.net);'
    Say '  - a USB-C cable that carries data, and an internet connection.'
    Wait-Enter 'Press Enter to start'

    Find-Game
    Get-Adb
    if (-not (Connect-Headset)) {
        Say "Run setup again once the headset is connected. If it still isn't found, see dxx-reality.net."
        Exit-Setup 1
    }
    $free = Shell 'df -k /sdcard' 20
    if ($free.Out -match '\n\S+\s+\d+\s+\d+\s+(\d+)') {
        $freeMb = [long]$Matches[1] / 1024
        Write-Detail "headset free: $freeMb MB"
        if ($freeMb -lt 400) {
            Warn ("The headset has only {0:N0} MB free; DXX-Reality needs about 300 MB with its extras." -f $freeMb)
            if (-not (Ask-YesNo 'Try anyway?' $true)) { Exit-Setup 2 }
        }
    }
    Install-App
    Copy-GameFiles
    Test-Install
    Show-Done
    Exit-Setup 0
} catch {
    Write-Detail ("unexpected: {0}`n{1}" -f $_.Exception.ToString(), $_.ScriptStackTrace)
    Bad "Something unexpected went wrong: $($_.Exception.Message)"
    Exit-Setup 1
}
