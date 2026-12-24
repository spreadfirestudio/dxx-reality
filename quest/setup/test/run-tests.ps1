# Tests setup.ps1 on a Windows runner (Windows PowerShell 5.1), with a
# pretend headset (fake-adb.ps1) and, once, Google's real adb with no
# headset. Run by .github/workflows/setup-test.yml and release-build.yml:
#   powershell -File quest\setup\test\run-tests.ps1 -SetupDir <extracted setup zip>
# Every run's console output and setup's logs go to -OutDir for the artifact.

param(
    [Parameter(Mandatory = $true)][string]$SetupDir,
    [string]$OutDir = (Join-Path $env:RUNNER_TEMP 'setup-test-out')
)

$ErrorActionPreference = 'Stop'
$failures = New-Object System.Collections.Generic.List[string]
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$setup = Join-Path $SetupDir 'files\setup.ps1'

function Check([bool]$ok, [string]$what) {
    if ($ok) { Write-Host "PASS  $what" -ForegroundColor Green }
    else { Write-Host "FAIL  $what" -ForegroundColor Red; $failures.Add($what) }
}

# --- 1. The scripts parse, and setup is plain ASCII -------------------------
foreach ($f in @($setup, (Join-Path $here 'fake-adb.ps1'))) {
    $tokens = $null; $errors = $null
    [void][System.Management.Automation.Language.Parser]::ParseFile($f, [ref]$tokens, [ref]$errors)
    Check ($errors.Count -eq 0) "parses: $f $(($errors | ForEach-Object { "line $($_.Extent.StartLineNumber): $($_.Message)" }) -join '; ')"
}
$bytes = [IO.File]::ReadAllBytes($setup)
Check (@($bytes | Where-Object { $_ -gt 127 }).Count -eq 0) 'setup.ps1 is plain ASCII'
foreach ($f in @('Setup.cmd', 'Save logs for a bug report.cmd', 'Copy screenshots from the headset.cmd', 'README.txt')) {
    $text = [IO.File]::ReadAllText((Join-Path $SetupDir $f))
    Check ($text -match "`r`n" -and $text -notmatch "[^`r]`n") "$f has Windows line endings"
}

# --- 1b. A download's allowance holds for every way of trying it -------------
# (Review of run 18: curl was given the whole allowance again after .NET's
# downloader had used it, past the extras' 30 minutes.)
$unit = (& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'unit-download.ps1') -SetupPath $setup | Out-String)
Write-Host $unit
Check ($unit -match 'clock 0: curl given (\d+) s' -and [int]$Matches[1] -ge 590 -and [int]$Matches[1] -le 600) 'download: curl given what is left of the allowance (about 600 s)'
Check ($unit -match 'clock 1797: curl given (\d+) s' -and [int]$Matches[1] -le 3) 'download: with 3 s left of the extras, curl given at most 3 s'
Check ($unit -match 'clock 1800: no curl') "download: with none left of the extras' 30 minutes, no curl"

# --- 2. The pretend adb -----------------------------------------------------
$fakeDir = Join-Path $env:RUNNER_TEMP 'fakeadb'
New-Item -ItemType Directory -Path $fakeDir -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $here 'fake-adb.ps1') -Destination $fakeDir -Force
$fakeExe = Join-Path $fakeDir 'adb.exe'
Add-Type -OutputType ConsoleApplication -OutputAssembly $fakeExe -TypeDefinition @'
using System;
using System.Diagnostics;
using System.IO;
using System.Text;
public static class FakeAdb {
    public static int Main(string[] args) {
        string dir = Path.GetDirectoryName(System.Reflection.Assembly.GetExecutingAssembly().Location);
        string argFile = Path.Combine(Path.GetTempPath(), "fakeadb-" + Guid.NewGuid().ToString("N") + ".txt");
        StringBuilder sb = new StringBuilder();
        foreach (string a in args) sb.AppendLine(Convert.ToBase64String(Encoding.UTF8.GetBytes(a)));
        File.WriteAllText(argFile, sb.ToString());
        ProcessStartInfo psi = new ProcessStartInfo("powershell.exe",
            "-NoProfile -ExecutionPolicy Bypass -File \"" + Path.Combine(dir, "fake-adb.ps1") + "\" \"" + argFile + "\"");
        psi.UseShellExecute = false;
        Process p = Process.Start(psi);
        p.WaitForExit();
        try { File.Delete(argFile); } catch { }
        return p.ExitCode;
    }
}
'@
Check (Test-Path -LiteralPath $fakeExe) 'the pretend adb was built'

# --- 3. A pretend copy of Descent a few folders down on the Desktop ---------
# A complete one (27 levels of a real level's size, files of the real files'
# sizes; not a version setup knows), and beside it an incomplete one setup
# must refuse: one tiny level, and a pig of zeros.
function New-FakeHog([string]$path, [int]$levels, [int]$levelSize, [int]$filler, [string]$ext = 'rdl') {
    $ms = New-Object IO.MemoryStream
    $w = New-Object IO.BinaryWriter($ms)
    $w.Write([byte[]][char[]]'DHF')
    $entries = @()
    for ($i = 1; $i -le $levels; $i++) { $entries += ,@(('level{0:D2}.{1}' -f $i, $ext), $levelSize) }
    if ($filler -gt 0) { $entries += ,@('descent.txb', $filler) }
    foreach ($e in $entries) {
        $name = New-Object byte[] 13
        $n = [Text.Encoding]::ASCII.GetBytes($e[0])
        [Array]::Copy($n, $name, $n.Length)
        $w.Write($name)
        $data = New-Object byte[] ([int]$e[1])
        (New-Object Random ([int]$e[1])).NextBytes($data)
        $w.Write([int]$data.Length)
        $w.Write($data)
    }
    $w.Flush()
    [IO.File]::WriteAllBytes($path, $ms.ToArray())
}
$desktop = [Environment]::GetFolderPath('Desktop')
$game = Join-Path $desktop 'Old games\1. Classics\Descent 1'
New-Item -ItemType Directory -Path $game -Force | Out-Null
New-FakeHog (Join-Path $game 'DESCENT.HOG') 27 30000 (4200000)
$pig = New-Object byte[] 2300000
(New-Object Random 5).NextBytes($pig)
[IO.File]::WriteAllBytes((Join-Path $game 'DESCENT.PIG'), $pig)
$hogMd5 = (Get-FileHash -LiteralPath (Join-Path $game 'DESCENT.HOG') -Algorithm MD5).Hash
$pigMd5 = (Get-FileHash -LiteralPath (Join-Path $game 'DESCENT.PIG') -Algorithm MD5).Hash
$broken = Join-Path $desktop 'Old games\broken copy'
New-Item -ItemType Directory -Path $broken -Force | Out-Null
New-FakeHog (Join-Path $broken 'descent.hog') 1 1 0
[IO.File]::WriteAllBytes((Join-Path $broken 'descent.pig'), (New-Object byte[] 100000))

# --- 4. The runs ----------------------------------------------------------------
$package = 'io.github.spreadfirestudio.dxxreality'
$workRoot = Join-Path $env:SystemDrive 'setup-test-work'
# $headset names the pretend headset (its storage and state); a new name is
# a fresh headset, a name used before is the same headset again.
# $workName names the folder setup keeps things in (a new name: a fresh PC).
function Invoke-Setup([string]$name, [string]$scenario, [string[]]$extra, [int]$minutes = 10, [string]$headset = $name, [string]$workName = $name) {
    $env:FAKEADB_HOME = Join-Path $env:RUNNER_TEMP "fake-$headset"
    $env:FAKEADB_SCENARIO = $scenario
    New-Item -ItemType Directory -Path $env:FAKEADB_HOME -Force | Out-Null
    # (Outside the runner's temp folder: setup searches the folder above its
    # own, which there would find the packs an earlier run downloaded.)
    $work = Join-Path $workRoot "work-$workName"
    $log = Join-Path $OutDir "$name-console.txt"
    $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $setup, '-Unattended', '-WorkDir', $work) + $extra
    Write-Host "--- $name ($scenario): setup.ps1 $($extra -join ' ')"
    $p = Start-Process -FilePath 'powershell.exe' -ArgumentList ($argList | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) `
        -RedirectStandardOutput $log -RedirectStandardError ($log + '.err') -NoNewWindow -PassThru
    $null = $p.Handle   # keeps the exit code readable
    if (-not $p.WaitForExit($minutes * 60000)) { try { $p.Kill() } catch { }; Check $false "$name finished within $minutes minutes"; return -99 }
    $p.WaitForExit()
    Get-Content -LiteralPath $log | ForEach-Object { Write-Host "    $_" }
    if ((Test-Path -LiteralPath ($log + '.err')) -and (Get-Item -LiteralPath ($log + '.err')).Length -gt 0) {
        Get-Content -LiteralPath ($log + '.err') | ForEach-Object { Write-Host "    ERR $_" -ForegroundColor Yellow }
    }
    $logDir = Join-Path $work 'logs'
    if (Test-Path -LiteralPath $logDir) { Copy-Item -LiteralPath $logDir -Destination (Join-Path $OutDir "$name-logs") -Recurse -Force }
    if (Test-Path -LiteralPath (Join-Path $env:FAKEADB_HOME 'calls.log')) { Copy-Item -LiteralPath (Join-Path $env:FAKEADB_HOME 'calls.log') -Destination (Join-Path $OutDir "$name-adb-calls.txt") }
    return $p.ExitCode
}
function Get-DeviceFile([string]$name) { return Join-Path $env:FAKEADB_HOME "device\sdcard\Android\data\$package\files\$name" }
function Test-DeviceFile([string]$name, [string]$md5) {
    $f = Get-DeviceFile $name
    return ((Test-Path -LiteralPath $f) -and (Get-FileHash -LiteralPath $f -Algorithm MD5).Hash -eq $md5)
}

function Get-Console([string]$name) { return (Get-Content -Raw (Join-Path $OutDir "$name-console.txt")) }
function Get-Calls() {
    $f = Join-Path $env:FAKEADB_HOME 'calls.log'
    if (Test-Path -LiteralPath $f) { return (Get-Content -Raw $f) }
    return ''
}

# a) Everything as it should be: the search finds the game on the Desktop
#    (and refuses the broken copy beside it), and the packs come from
#    DXX-Rebirth's site or the Internet Archive.
$code = Invoke-Setup 'normal' 'normal' @('-AdbPath', $fakeExe)
Check ($code -eq 0) "normal: setup finished (exit $code)"
Check (Test-DeviceFile 'descent.hog' $hogMd5) 'normal: descent.hog on the headset, intact'
Check (Test-DeviceFile 'descent.pig' $pigMd5) 'normal: descent.pig on the headset, intact'
$hires = Get-DeviceFile 'd1xr-hires.dxa'
$music = Get-DeviceFile 'd1xr-sc55-music.dxa'
Check ((Test-Path $hires) -and (Get-FileHash $hires).Hash -eq 'B30A164FA9C6DFF05EDA6D50F777777DF843968D32053F5CC9453FE89D5BED19') 'normal: the high-resolution pack downloaded and checked'
Check ((Test-Path $music) -and (Get-FileHash $music).Hash -eq 'B27F7B9DC5F9C2744402C56C9499DFD9503C17E73A2A5223E745529D7867962F') 'normal: the SC-55 music pack downloaded and checked'
Check (-not (Get-ChildItem (Split-Path $hires) -Filter '*.part' -ErrorAction SilentlyContinue)) 'normal: no temporary files left on the headset'
# The packs it added noted for the game (it uses them from its next start).
$note = Get-DeviceFile 'extras-added.txt'
$noted = @()
if (Test-Path -LiteralPath $note) { $noted = @(Get-Content -LiteralPath $note) }
$expected = @(@('d1xr-hires.dxa', 'd1xr-sc55-music.dxa') | Where-Object { Test-Path -LiteralPath (Get-DeviceFile $_) })
Check ($expected.Count -gt 0 -and ($noted -join ',') -eq ($expected -join ',')) "normal: the packs it added noted for the game ($($noted -join ', '))"
# Where the packs came from (DXX-Rebirth's add-ons zip first, the Internet
# Archive if that fails): told, not checked, so a day when DXX-Rebirth's site
# is down doesn't stop a release.
$details = (Get-ChildItem -LiteralPath (Join-Path $OutDir 'normal-logs') -Filter '*details.txt' -ErrorAction SilentlyContinue |
            ForEach-Object { Get-Content -LiteralPath $_.FullName }) -join "`n"
($details -split "`n") | Where-Object { $_ -match 'pack |add-ons' } | ForEach-Object { Write-Host "    $_" }
if ($details -match "d1xr-sc55-music.dxa from DXX-Rebirth's add-ons") { Write-Host "NOTE  the packs came from DXX-Rebirth's own add-ons zip" -ForegroundColor Green }
else { Write-Host "NOTE  DXX-Rebirth's add-ons zip wasn't used; the packs came from the Internet Archive" -ForegroundColor Yellow }
$console = Get-Console 'normal'
Check ($console -match 'running in your headset') 'normal: the launch check saw the first frame'
Check ($console -match [regex]::Escape($game)) 'normal: found the game in Desktop\Old games\1. Classics\Descent 1'
Check ($console -match 'unverified') 'normal: the copy was called unverified (not a version setup knows)'
Check ($console -match "don't look like a complete copy") 'normal: the broken copy beside it was refused'
Check ($console -notmatch [regex]::Escape($broken) + '\s*\r?\n\s*\(the full') 'normal: the broken copy was not offered as the full game'

# b) Run again: everything is already there, nothing copied twice.
$code = Invoke-Setup 'again' 'normal' @('-AdbPath', $fakeExe) 10 'normal'
Check ($code -eq 0) "again: setup finished (exit $code)"
$console = Get-Console 'again'
Check ($console -match 'is already installed') 'again: the same app was not installed again'
Check ($console -match 'descent.hog is already there') 'again: the game files were not copied again'
Check ($console -match 'already on the headset') 'again: the packs were left as they are'

# b2) An earlier run's note still on the headset (the game not started
#     since: the music noted, in upper case, twice, with a name the game
#     doesn't know), and this run adds the high-resolution pack: the note
#     holds both packs, each once, and nothing else.
Remove-Item -LiteralPath (Get-DeviceFile 'd1xr-hires.dxa') -Force
[IO.File]::WriteAllText((Get-DeviceFile 'extras-added.txt'), "D1XR-SC55-MUSIC.DXA`r`nd1xr-sc55-music.dxa`r`nsomething-else.dxa`r`n")
$code = Invoke-Setup 'pending' 'normal' @('-AdbPath', $fakeExe) 10 'normal' 'normal'
Check ($code -eq 0) "pending: setup finished (exit $code)"
$hires = Get-DeviceFile 'd1xr-hires.dxa'
Check ((Test-Path $hires) -and (Get-FileHash $hires).Hash -eq 'B30A164FA9C6DFF05EDA6D50F777777DF843968D32053F5CC9453FE89D5BED19') 'pending: the high-resolution pack added again'
$noted = @()
$note = Get-DeviceFile 'extras-added.txt'
if (Test-Path -LiteralPath $note) { $noted = @(Get-Content -LiteralPath $note) }
Check (($noted -join ',') -eq 'd1xr-hires.dxa,d1xr-sc55-music.dxa') "pending: the earlier note's pack kept with the new one ($($noted -join ', '))"

# c) The headset hasn't allowed the PC at first.
$code = Invoke-Setup 'unauthorized' 'unauthorized' @('-AdbPath', $fakeExe, '-NoPacks')
Check ($code -eq 0) "unauthorized: setup finished once the headset allowed the PC (exit $code)"
Check ((Get-Console 'unauthorized') -match 'has not allowed this PC') 'unauthorized: it said what to do'

# d) Another copy of the app, signed differently, with a pilot in its folder:
#    setup must leave it alone and say how to replace it.
function New-Pilot([string]$headset) {
    $saves = Join-Path $env:RUNNER_TEMP "fake-$headset\device\sdcard\Android\data\$package\files"
    New-Item -ItemType Directory -Path $saves -Force | Out-Null
    Set-Content -LiteralPath (Join-Path $saves 'pilot.plr') -Value 'a pilot'
    Set-Content -LiteralPath (Join-Path $saves 'd1xr-custom.dxa') -Value 'a pack of the player''s own'
}
function Get-State() { return (Get-Content -Raw (Join-Path $env:FAKEADB_HOME 'state.json') | ConvertFrom-Json) }
New-Pilot 'incompatible'
$code = Invoke-Setup 'incompatible' 'incompatible' @('-AdbPath', $fakeExe, '-NoPacks')
Check ($code -eq 1) "incompatible: setup stopped (exit $code)"
Check (@((Get-State).packages | Where-Object { $_.signer -eq 'other' }).Count -eq 1) 'incompatible: the other copy is still installed'
Check (Test-Path -LiteralPath (Get-DeviceFile 'pilot.plr')) 'incompatible: the pilot is untouched'
Check ((Get-Calls) -notmatch 'uninstall') 'incompatible: nothing was uninstalled'
Check ((Get-Console 'incompatible') -match 'leaves it as it is') 'incompatible: it said it leaves the other copy'

# e) The headset asleep at first: the game's first start does nothing, so
#    setup starts it again. Setup never makes the game's folder itself.
$code = Invoke-Setup 'shellmkdir' 'shellmkdir' @('-AdbPath', $fakeExe, '-NoPacks')
Check ($code -eq 0) "asleep: setup finished (exit $code)"
Check ((Get-Calls) -notmatch 'mkdir') 'asleep: setup made no folder itself'
Check ((Get-Calls) -notmatch 'rm -rf|rmdir') 'asleep: nothing was deleted'
Check ((Get-Console 'shellmkdir') -match 'running in your headset') 'asleep: the game started'

# e1) The game's folder already there, made by something else, holding only
#     what setup copies. Unattended, setup doesn't repair it: it stops and
#     says how to fix it.
function New-ForeignDir([string]$headset, [string[]]$names) {
    $dir = Join-Path $env:RUNNER_TEMP "fake-$headset\device\sdcard\Android\data\$package\files"
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    foreach ($n in $names) {
        if ($n.EndsWith('/')) { New-Item -ItemType Directory -Path (Join-Path $dir $n.TrimEnd('/')) -Force | Out-Null; Set-Content -LiteralPath (Join-Path $dir ($n + 'pilot.plr')) -Value 'a pilot' }
        else { Set-Content -LiteralPath (Join-Path $dir $n) -Value 'the player''s' }
    }
}
New-ForeignDir 'foreigndir' @()
$code = Invoke-Setup 'foreigndir' 'foreigndir' @('-AdbPath', $fakeExe, '-NoPacks')
Check ($code -eq 1) "foreigndir: setup stopped without a yes (exit $code)"
Check ((Get-Console 'foreigndir') -match 'uninstall DXX-Reality from the headset') 'foreigndir: it said how to fix it'
Check ((Get-Calls) -notmatch "rmdir|rm -rf|rm -f '[^']*/files/(descent\.(hog|pig)|pilot\.old|Players)'") 'foreigndir: nothing was deleted'
Check (Test-DeviceFile 'descent.hog' $hogMd5) 'foreigndir: the copied files are still there'

# e1b) The same with a yes: setup's own files deleted one by one, the empty
#      folder removed, made again by the game, the files copied again.
New-ForeignDir 'foreigndir-yes' @()
$code = Invoke-Setup 'foreigndir-yes' 'foreigndir' @('-AdbPath', $fakeExe, '-NoPacks', '-TestAllowRepair')
Check ($code -eq 0) "foreigndir-yes: setup repaired the folder (exit $code)"
Check ((Get-Console 'foreigndir-yes') -match 'running in your headset') 'foreigndir-yes: the game started'
Check ((Get-Calls) -notmatch 'rm -rf') 'foreigndir-yes: no folder deleted with its contents'
Check (Test-DeviceFile 'descent.pig' $pigMd5) 'foreigndir-yes: descent.pig on the headset'

# e1c) A yes, but the folder holds something else (a .old file, a folder):
#      nothing is deleted.
New-ForeignDir 'foreigndir-mine' @('pilot.old', 'Players/')
$code = Invoke-Setup 'foreigndir-mine' 'foreigndir' @('-AdbPath', $fakeExe, '-NoPacks', '-TestAllowRepair')
Check ($code -eq 1) "foreigndir-mine: setup stopped (exit $code)"
Check ((Get-Calls) -notmatch "rmdir|rm -rf|rm -f '[^']*/files/(descent\.(hog|pig)|pilot\.old|Players)'") 'foreigndir-mine: nothing was deleted'
Check ((Test-Path -LiteralPath (Get-DeviceFile 'pilot.old')) -and (Test-Path -LiteralPath (Get-DeviceFile 'Players\pilot.plr'))) "foreigndir-mine: the player's files are untouched"

# e1d) Replacing game files: the old descent.pig can't be set aside. Setup
#      stops, and the headset is as it was (no new descent.hog beside the
#      old descent.pig).
function New-OldPig([string]$headset) {
    $dir = Join-Path $env:RUNNER_TEMP "fake-$headset\device\sdcard\Android\data\$package\files"
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    $bytes = New-Object byte[] 300000
    (New-Object Random 9).NextBytes($bytes)
    [IO.File]::WriteAllBytes((Join-Path $dir 'descent.pig'), $bytes)
    return (Get-FileHash -LiteralPath (Join-Path $dir 'descent.pig') -Algorithm MD5).Hash
}
$oldPig = New-OldPig 'asidefail'
$code = Invoke-Setup 'asidefail' 'asidefail' @('-AdbPath', $fakeExe, '-NoPacks')
Check ($code -eq 1) "asidefail: setup stopped (exit $code)"
Check (Test-DeviceFile 'descent.pig' $oldPig) 'asidefail: the old descent.pig is in place'
Check (-not (Test-Path -LiteralPath (Get-DeviceFile 'descent.hog'))) 'asidefail: no new descent.hog beside it'
Check (-not (Get-ChildItem -LiteralPath (Split-Path (Get-DeviceFile 'x')) -Filter '*.part')) 'asidefail: no temporary files left'
Check ((Get-Console 'asidefail') -match "couldn't be set aside") 'asidefail: it said so'

# e1e) The new descent.pig can't be put in place, nor the old one back:
#      setup says so plainly, and the old one is kept as descent.pig.old.
#      Run again, setup finishes and removes it.
$oldPig = New-OldPig 'restorefail'
$code = Invoke-Setup 'restorefail' 'restorefail' @('-AdbPath', $fakeExe, '-NoPacks')
$console = Get-Console 'restorefail'
Check ($code -eq 1) "restorefail: setup stopped (exit $code)"
Check (Test-DeviceFile 'descent.pig.old' $oldPig) 'restorefail: the old descent.pig is kept as descent.pig.old'
Check ($console -match 'kept on the headset as\s+descent\.pig\.old') 'restorefail: it said where the old one is'
Check ($console -notmatch 'as they were before') 'restorefail: it did not claim everything was put back'
$code = Invoke-Setup 'restorefail-again' 'normal' @('-AdbPath', $fakeExe, '-NoPacks') 10 'restorefail'
Check ($code -eq 0) "restorefail-again: setup finished (exit $code)"
Check ((Test-DeviceFile 'descent.hog' $hogMd5) -and (Test-DeviceFile 'descent.pig' $pigMd5)) 'restorefail-again: the new pair is in place'
Check (-not (Test-Path -LiteralPath (Get-DeviceFile 'descent.pig.old'))) 'restorefail-again: descent.pig.old removed once the pair was checked'

# e2) A long launch log, trimmed as the app trims it: the launch is still
#     seen, and nothing is deleted.
$code = Invoke-Setup 'rotatedlog' 'rotatedlog' @('-AdbPath', $fakeExe, '-NoPacks')
Check ($code -eq 0) "rotatedlog: setup finished (exit $code)"
Check ((Get-Console 'rotatedlog') -match 'running in your headset') 'rotatedlog: the launch was seen in a trimmed log'
Check ((Get-Calls) -notmatch 'rm \| -rf|rm -rf') 'rotatedlog: nothing was deleted'

# e3) The launch log can't be read: setup says it couldn't confirm, and
#     deletes nothing.
$code = Invoke-Setup 'logfail' 'logfail' @('-AdbPath', $fakeExe, '-NoPacks')
Check ($code -eq 0) "logfail: setup finished (exit $code)"
Check ((Get-Console 'logfail') -match "couldn't confirm") 'logfail: it said it could not confirm the start'
Check ((Get-Calls) -notmatch 'rm -rf') 'logfail: nothing was deleted'

# e4) A phone connected too: nothing is sent to it.
$code = Invoke-Setup 'phone' 'phone' @('-AdbPath', $fakeExe, '-NoPacks')
Check ($code -eq 0) "phone: setup finished (exit $code)"
Check ((Get-Calls) -notmatch '-s \| PHONE123') 'phone: nothing was sent to the phone'

# e5) A copy cut short: tried again, checked, and in place.
$code = Invoke-Setup 'pushfail' 'pushfail' @('-AdbPath', $fakeExe, '-NoPacks')
Check ($code -eq 0) "pushfail: setup finished (exit $code)"
Check (Test-DeviceFile 'descent.hog' $hogMd5) 'pushfail: descent.hog on the headset, intact'

# e6) DXX-Rebirth's site and the Internet Archive both gone: the extras are
#     skipped and the install still finishes.
$code = Invoke-Setup 'deadpacks' 'normal' @('-AdbPath', $fakeExe, '-TestDeadPackSites') 15
Check ($code -eq 0) "deadpacks: setup finished without the extras (exit $code)"
Check (Test-DeviceFile 'descent.hog' $hogMd5) 'deadpacks: descent.hog on the headset'
Check (-not (Test-Path -LiteralPath (Get-DeviceFile 'd1xr-sc55-music.dxa'))) 'deadpacks: no music pack, as expected'
$console = Get-Console 'deadpacks'
Check ($console -match 'works without') 'deadpacks: it said DXX-Reality works without them'
Check ($console -match 'running in your headset') 'deadpacks: the game started'

# e6b) Only the high-resolution pack missing (the music already on the
#      headset), both sites gone: 1.4 MB asked about, and DXX-Rebirth's
#      150 MB zip asked about before it is tried (review of run 18).
Set-Content -LiteralPath (Get-DeviceFile 'd1xr-sc55-music.dxa') -Value 'stands in for the music pack'
$code = Invoke-Setup 'hiresonly' 'normal' @('-AdbPath', $fakeExe, '-TestDeadPackSites') 15 'deadpacks'
Check ($code -eq 0) "hiresonly: setup finished (exit $code)"
$console = Get-Console 'hiresonly'
Check ($console -match 'Add\s+it\s+\(about\s+1\.4\s+MB\s+to\s+download\)') 'hiresonly: it asked about 1.4 MB, not 150 MB'
Check ($console -match "Internet\s+Archive\s+didn't\s+give\s+d1xr-hires\.dxa\.\s+Get\s+it\s+from\s+DXX-Rebirth's\s+add-ons\s+instead\s+\(about\s+150\s+MB") 'hiresonly: it asked before the 150 MB zip'
Check ($console -match "Couldn't\s+get\s+d1xr-hires\.dxa\s+right\s+now") 'hiresonly: it said it works without it'

# e7) A copy in Steam's usual folder (as in a playtest: Steam's Descent
#     keeps its files in common\Descent\descent): the first search
#     finds it, with no searching every drive.
$steamRoot = Join-Path ${env:ProgramFiles(x86)} 'Steam'
$madeSteam = -not (Test-Path -LiteralPath $steamRoot)
$steamGame = Join-Path $steamRoot 'steamapps\common\Descent\descent'
New-Item -ItemType Directory -Path $steamGame -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $game 'DESCENT.HOG') -Destination (Join-Path $steamGame 'DESCENT.HOG')
Copy-Item -LiteralPath (Join-Path $game 'DESCENT.PIG') -Destination (Join-Path $steamGame 'DESCENT.PIG')
$code = Invoke-Setup 'steam' 'normal' @('-AdbPath', $fakeExe, '-NoPacks')
Check ($code -eq 0) "steam: setup finished (exit $code)"
Check ((Get-Console 'steam') -match [regex]::Escape($steamGame)) "steam: found the copy in Steam's folder"
$details = (Get-ChildItem -LiteralPath (Join-Path $OutDir 'steam-logs') -Filter '*details.txt' -ErrorAction SilentlyContinue |
            ForEach-Object { Get-Content -LiteralPath $_.FullName }) -join "`n"
Check ($details -notmatch 'searched 0 folders') 'steam: no search came back empty-handed'
if ($madeSteam) { Remove-Item -LiteralPath $steamRoot -Recurse -Force -ErrorAction SilentlyContinue }
else { Remove-Item -LiteralPath (Join-Path $steamRoot 'steamapps\common\Descent') -Recurse -Force -ErrorAction SilentlyContinue }

# e8) The free shareware route and the launch check's verdicts (build 159,
#     a review of Release build run 35). A pretend shareware copy (7 levels,
#     a version setup doesn't know), given with -GameDir: setup installs
#     DXX-Reality without game files. Then half a copy on the headset (each
#     file alone) with a pilot, a shareware save and the shareware's folder;
#     the free route over a full install; moving up with a shareware save;
#     and an app that finds none of the files setup copied. The game's folder
#     is the game's own in each, so no repair is offered and, above all, no
#     advice to uninstall; nothing is deleted.
$demo = Join-Path $env:SystemDrive 'setup-test-demo\Descent'
New-Item -ItemType Directory -Path $demo -Force | Out-Null
New-FakeHog (Join-Path $demo 'descent.hog') 7 30000 1000000 'sdl'
$demoPig = New-Object byte[] 2600000
(New-Object Random 7).NextBytes($demoPig)
[IO.File]::WriteAllBytes((Join-Path $demo 'descent.pig'), $demoPig)

# A pretend headset whose game folder the game made (so it is the game's),
# holding these files (a name with / goes in a subfolder).
function New-AppDir([string]$headset, [string[]]$names) {
    $homeDir = Join-Path $env:RUNNER_TEMP "fake-$headset"
    $dir = Join-Path $homeDir "device\sdcard\Android\data\$package\files"
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    foreach ($n in $names) {
        $p = Join-Path $dir ($n -replace '/', '\')
        New-Item -ItemType Directory -Path (Split-Path -Parent $p) -Force | Out-Null
        Set-Content -LiteralPath $p -Value ('stands in for ' + $n)
    }
    $st = New-Object psobject -Property @{ packages = @(); running = ''; appDirs = @("/sdcard/Android/data/$package/files"); deviceLists = 0; amStarts = 0; launches = 0; pushes = 0 }
    $st | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $homeDir 'state.json') -Encoding UTF8
}

# e8a) A clean free install: the game's welcome counts as its start.
$code = Invoke-Setup 'free-clean' 'normal' @('-AdbPath', $fakeExe, '-NoPacks', '-GameDir', $demo)
$console = Get-Console 'free-clean'
Check ($code -eq 0) "free-clean: setup finished (exit $code)"
Check ($console -match 'Installing\s+DXX-Reality\s+for\s+the\s+free\s+shareware') 'free-clean: the free route'
Check ($console -match 'waiting\s+in\s+your\s+headset') 'free-clean: the welcome counted as the start'
Check (-not (Test-Path -LiteralPath (Get-DeviceFile 'descent.hog'))) 'free-clean: no game files sent'
Check ($console -notmatch 'To\s+fix\s+it:\s+uninstall') 'free-clean: no advice to uninstall'

# e8b, e8c) Half a copy on the headset (descent.hog alone, then descent.pig
#     alone) on the free route: setup names the missing file, changes
#     nothing, and doesn't advise uninstalling.
foreach ($case in @(@('free-halfhog', 'descent.hog', 'descent.pig'), @('free-halfpig', 'descent.pig', 'descent.hog'))) {
    $name = $case[0]; $have = $case[1]; $gone = $case[2]
    New-AppDir $name @($have, 'pilot.plr', 'pilot.wg0', 'shareware/readme.txt')
    $code = Invoke-Setup $name 'normal' @('-AdbPath', $fakeExe, '-NoPacks', '-GameDir', $demo)
    $console = Get-Console $name
    Check ($code -eq 1) "${name}: setup stopped, the game not confirmed (exit $code)"
    Check ($console -match ("(?s)couldn't\s+read\s+both\s+Descent\s+files.*?" + [regex]::Escape($gone) + '\s+is\s+missing')) "${name}: it named the missing $gone"
    Check ($console -match 'move\s+the\s+incomplete\s+game\s+files') "${name}: it said how to play the free shareware instead"
    Check ($console -notmatch 'To\s+fix\s+it:\s+uninstall') "${name}: no advice to uninstall"
    Check ($console -notmatch "can't\s+use\s+its\s+folder") "${name}: the folder not blamed"
    Check ((Test-Path -LiteralPath (Get-DeviceFile $have)) -and (Test-Path -LiteralPath (Get-DeviceFile 'pilot.plr')) -and (Test-Path -LiteralPath (Get-DeviceFile 'pilot.wg0')) -and (Test-Path -LiteralPath (Get-DeviceFile 'shareware\readme.txt'))) "${name}: the half copy, pilot, save and shareware folder untouched"
    Check ((Get-Calls) -notmatch 'rmdir|rm -rf|uninstall') "${name}: nothing removed, nothing uninstalled"
}

# e8d) The free route over a full install: the full game stays and starts.
$code = Invoke-Setup 'free-overfull-1' 'normal' @('-AdbPath', $fakeExe, '-NoPacks', '-GameDir', $game) 10 'free-overfull'
Check ($code -eq 0) "free-overfull-1: the full game installed first (exit $code)"
$code = Invoke-Setup 'free-overfull' 'normal' @('-AdbPath', $fakeExe, '-NoPacks', '-GameDir', $demo) 10 'free-overfull'
Check ($code -eq 0) "free-overfull: setup finished (exit $code)"
Check ((Get-Console 'free-overfull') -match 'running\s+in\s+your\s+headset') 'free-overfull: the full game started'
Check ((Test-DeviceFile 'descent.hog' $hogMd5) -and (Test-DeviceFile 'descent.pig' $pigMd5)) 'free-overfull: the full game files untouched'

# e8e) Moving up from the shareware with a shareware save: the note, the
#     full game, and the save and shareware folder kept.
New-AppDir 'upgrade-wg0' @('pilot.plr', 'pilot.wg0', 'shareware/descent.hog', 'shareware/descent.pig')
$code = Invoke-Setup 'upgrade-wg0' 'normal' @('-AdbPath', $fakeExe, '-NoPacks', '-GameDir', $game)
$console = Get-Console 'upgrade-wg0'
Check ($code -eq 0) "upgrade-wg0: setup finished (exit $code)"
Check ($console -match 'saved\s+games\s+from\s+the\s+free\s+shareware') 'upgrade-wg0: the note on shareware saves'
Check ($console -match 'running\s+in\s+your\s+headset') 'upgrade-wg0: the full game started'
Check ((Test-DeviceFile 'descent.hog' $hogMd5) -and (Test-DeviceFile 'descent.pig' $pigMd5)) 'upgrade-wg0: the full game files in place'
Check ((Test-Path -LiteralPath (Get-DeviceFile 'pilot.wg0')) -and (Test-Path -LiteralPath (Get-DeviceFile 'shareware\descent.hog'))) 'upgrade-wg0: the shareware save and folder kept'

# e8f) Both files copied and checked, yet the app finds none (its welcome):
#     not reported as a success; no advice to uninstall.
$code = Invoke-Setup 'full-blind' 'blindapp' @('-AdbPath', $fakeExe, '-NoPacks', '-GameDir', $game)
$console = Get-Console 'full-blind'
Check ($code -eq 1) "full-blind: setup stopped, the full game not confirmed (exit $code)"
Check ($console -match "full\s+game\s+isn't\s+confirmed") 'full-blind: it said the full game is not confirmed'
Check ($console -notmatch 'Running\s+setup\s+again\s+updates') 'full-blind: no success footer'
Check ($console -notmatch 'To\s+fix\s+it:\s+uninstall') 'full-blind: no advice to uninstall'
Check ((Test-DeviceFile 'descent.hog' $hogMd5) -and (Test-DeviceFile 'descent.pig' $pigMd5)) 'full-blind: the copied files still there'

Remove-Item -LiteralPath (Split-Path -Parent $demo) -Recurse -Force -ErrorAction SilentlyContinue

# f) The logs saved for a bug report, with names and serial numbers out.
$code = Invoke-Setup 'logs' 'normal' @('-AdbPath', $fakeExe, '-SaveLogs') 10 'normal'
Check ($code -eq 0) "logs: saved (exit $code)"
$zip = Get-ChildItem -LiteralPath $desktop -Filter 'DXX-Reality logs *.zip' -ErrorAction SilentlyContinue | Select-Object -First 1
Check ($null -ne $zip) 'logs: the zip is on the Desktop'
if ($zip) {
    Copy-Item -LiteralPath $zip.FullName -Destination $OutDir
    $unz = Join-Path $env:RUNNER_TEMP 'report-check'
    Expand-Archive -LiteralPath $zip.FullName -DestinationPath $unz -Force
    $all = (Get-ChildItem -LiteralPath $unz -File | ForEach-Object { Get-Content -Raw $_.FullName }) -join "`n"
    Check (Test-Path (Join-Path $unz 'headset.txt')) 'logs: headset.txt in the report'
    Check ($all -match 'SDL started, ours') "logs: the game's own system log lines are in it"
    Check ($all -notmatch 'not ours') "logs: no lines of other processes (a generic SDL tag, a number used again, the test build)"
    $sys = @(Get-Content -LiteralPath (Join-Path $unz 'system-log.txt') -ErrorAction SilentlyContinue)
    Check (@($sys | Where-Object { $_ -like '*shader compile failed*' }).Count -eq 20) 'logs: an error repeated 30 times kept 20 times'
    Check (@($sys | Where-Object { $_ -eq '--- 10 more like the line above left out, the last at 12-15 10:00:00.429 ---' }).Count -eq 1) 'logs: then a line counting the 10 left out, with the time of the last'
    Check ($all -notmatch [regex]::Escape($env:USERNAME)) 'logs: no Windows user name in it'
    Check ($all -notmatch [regex]::Escape($env:COMPUTERNAME)) "logs: no PC name in it"
    Check ($all -notmatch 'FAKE123') "logs: no headset serial number in it"
    Check ((Get-Console 'logs') -match 'It holds:') 'logs: it listed what the zip holds'
}

# f2) Screenshots: copied to Pictures and checked by MD5, left on the headset
#     (no by default); again, nothing copied twice.
$pic = Join-Path ([Environment]::GetFolderPath('MyPictures')) 'DXX-Reality screenshots'
function New-Shot([string]$headset, [string]$name, [int]$seed) {
    $dir = Join-Path $env:RUNNER_TEMP "fake-$headset\device\sdcard\Android\data\$package\files\screenshots"
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    $bytes = New-Object byte[] 60000
    (New-Object Random $seed).NextBytes($bytes)
    [IO.File]::WriteAllBytes((Join-Path $dir $name), $bytes)
    Set-Content -LiteralPath (Join-Path $dir ($name -replace '\.png$', '.txt')) -Value 'eye=left'
    return (Get-FileHash -LiteralPath (Join-Path $dir $name)).Hash
}
function Test-ShotOnHeadset([string]$headset, [string]$name) {
    return (Test-Path -LiteralPath (Join-Path $env:RUNNER_TEMP "fake-$headset\device\sdcard\Android\data\$package\files\screenshots\$name"))
}
function Get-PicHash([string]$name) {
    $f = Join-Path $pic $name
    if (Test-Path -LiteralPath $f) { return (Get-FileHash -LiteralPath $f).Hash }
    return ''
}
function Test-NoPart() { return -not (Get-ChildItem -LiteralPath $pic -Filter '*.part' -ErrorAction SilentlyContinue) }

$h1 = New-Shot 'shots' 'shot-20261216-070000-1.png' 11
$code = Invoke-Setup 'shots' 'normal' @('-AdbPath', $fakeExe, '-CopyScreenshots')
Check ($code -eq 0) "shots: copied (exit $code)"
Check ((Get-PicHash 'shot-20261216-070000-1.png') -eq $h1) 'shots: in Pictures\DXX-Reality screenshots, intact'
Check (Test-ShotOnHeadset 'shots' 'shot-20261216-070000-1.png') 'shots: still on the headset (not deleted without a yes)'
$code = Invoke-Setup 'shots-again' 'normal' @('-AdbPath', $fakeExe, '-CopyScreenshots') 5 'shots'
Check ($code -eq 0) "shots-again: finished (exit $code)"
Check (-not (Test-Path -LiteralPath (Join-Path $pic 'shot-20261216-070000-1-2.png'))) 'shots-again: the same picture not copied twice'

# f3) A different picture on the PC under the same name: kept; the new one
#     gets a numbered name.
$mine = New-Object byte[] 5000
(New-Object Random 99).NextBytes($mine)
New-Item -ItemType Directory -Path $pic -Force | Out-Null
[IO.File]::WriteAllBytes((Join-Path $pic 'shot-20261216-080000-1.png'), $mine)
$mineHash = Get-PicHash 'shot-20261216-080000-1.png'
$h2 = New-Shot 'shotclash' 'shot-20261216-080000-1.png' 12
$code = Invoke-Setup 'shotclash' 'normal' @('-AdbPath', $fakeExe, '-CopyScreenshots')
Check ($code -eq 0) "shotclash: copied (exit $code)"
Check ((Get-PicHash 'shot-20261216-080000-1.png') -eq $mineHash) "shotclash: the PC's own picture kept"
Check ((Get-PicHash 'shot-20261216-080000-1-2.png') -eq $h2) 'shotclash: the new one beside it as ...-2.png'

# f4) A copy that arrives changed (same size): not counted, nothing left.
$h3 = New-Shot 'shotcorrupt' 'shot-20261216-090000-1.png' 13
$code = Invoke-Setup 'shotcorrupt' 'shotcorrupt' @('-AdbPath', $fakeExe, '-CopyScreenshots', '-TestDeleteShots')
Check ($code -eq 1) "shotcorrupt: stopped (exit $code)"
Check (-not (Test-Path -LiteralPath (Join-Path $pic 'shot-20261216-090000-1.png'))) 'shotcorrupt: no changed copy kept'
Check (Test-NoPart) 'shotcorrupt: no temporary file left'
Check (Test-ShotOnHeadset 'shotcorrupt' 'shot-20261216-090000-1.png') 'shotcorrupt: not deleted from the headset'

# f5) The last step (moving into place) fails: not counted, not deleted.
$h4 = New-Shot 'shotmove' 'shot-20261216-100000-1.png' 14
$code = Invoke-Setup 'shotmove' 'normal' @('-AdbPath', $fakeExe, '-CopyScreenshots', '-TestDeleteShots', '-TestFailMove')
Check ($code -eq 1) "shotmove: stopped (exit $code)"
Check (-not (Test-Path -LiteralPath (Join-Path $pic 'shot-20261216-100000-1.png'))) 'shotmove: no copy claimed'
Check (Test-NoPart) 'shotmove: no temporary file left'
Check (Test-ShotOnHeadset 'shotmove' 'shot-20261216-100000-1.png') 'shotmove: not deleted from the headset'

# f6) A folder that can't be listed is not "no screenshots"; no folder is.
[void](New-Shot 'shotlistfail' 'shot-20261216-110000-1.png' 15)
$code = Invoke-Setup 'shotlistfail' 'shotlistfail' @('-AdbPath', $fakeExe, '-CopyScreenshots')
Check ($code -eq 1) "shotlistfail: stopped (exit $code)"
Check ((Get-Console 'shotlistfail') -match "Couldn't read" -and (Get-Console 'shotlistfail') -notmatch 'no screenshots') 'shotlistfail: said the folder could not be read'
New-Item -ItemType Directory -Path (Join-Path $env:RUNNER_TEMP "fake-shotnone\device\sdcard\Android\data\$package\files") -Force | Out-Null
$code = Invoke-Setup 'shotnone' 'normal' @('-AdbPath', $fakeExe, '-CopyScreenshots')
Check ($code -eq 0) "shotnone: finished (exit $code)"
Check ((Get-Console 'shotnone') -match 'no screenshots') 'shotnone: said there are none'

# f7) Deleting with a yes: gone from the headset, checked. And a deletion
#     that silently does nothing is reported, not called done.
$h5 = New-Shot 'shotdel' 'shot-20261216-120000-1.png' 16
$code = Invoke-Setup 'shotdel' 'normal' @('-AdbPath', $fakeExe, '-CopyScreenshots', '-TestDeleteShots')
Check ($code -eq 0) "shotdel: copied and deleted (exit $code)"
Check ((Get-PicHash 'shot-20261216-120000-1.png') -eq $h5) 'shotdel: on the PC, intact'
Check (-not (Test-ShotOnHeadset 'shotdel' 'shot-20261216-120000-1.png')) 'shotdel: deleted from the headset'
$h6 = New-Shot 'shotrmfail' 'shot-20261216-130000-1.png' 17
$code = Invoke-Setup 'shotrmfail' 'shotrmfail' @('-AdbPath', $fakeExe, '-CopyScreenshots', '-TestDeleteShots')
Check ($code -eq 1) "shotrmfail: reported (exit $code)"
Check ((Get-Console 'shotrmfail') -match "couldn't\s+be\s+deleted" -and (Get-Console 'shotrmfail') -cnotmatch 'Deleted from the headset\.') 'shotrmfail: said it could not delete them'
Check ((Get-PicHash 'shot-20261216-130000-1.png') -eq $h6) 'shotrmfail: the copy on the PC kept'

# g) Google's real adb, downloaded and checked, with no headset: setup must
#    say so and stop.
$code = Invoke-Setup 'realadb' 'normal' @('-GameDir', $game, '-NoPacks') 8
Check ($code -eq 1) "realadb: stopped with no headset (exit $code)"
$console = Get-Console 'realadb'
Check ($console -match "checked that it is Google's") "realadb: downloaded adb from Google and checked its signature"
Check ($console -match 'No headset found') 'realadb: said no headset was found'
Check ($console -match 'driver') "realadb: mentioned Meta's USB driver"

# g2) The kept copy tampered with: setup doesn't run it, and downloads it again.
$kept = Join-Path $workRoot 'work-realadb\platform-tools'
if (Test-Path -LiteralPath $kept) {
    & (Join-Path $kept 'adb.exe') kill-server 2>$null | Out-Null
    Start-Sleep -Seconds 2
    [IO.File]::WriteAllBytes((Join-Path $kept 'AdbWinApi.dll'), [byte[]](1..200))
}
$code = Invoke-Setup 'realadb2' 'normal' @('-GameDir', $game, '-NoPacks') 8 'realadb2' 'realadb'
$console = Get-Console 'realadb2'
Check ($console -match "checked that it is Google's" -and $console -notmatch 'downloaded by an earlier setup') 'realadb2: a tampered kept copy was not used; adb downloaded again'

# Stop the real adb server, so the runner can clean up.
$realAdb = Join-Path $workRoot 'work-realadb\platform-tools\adb.exe'
if (Test-Path -LiteralPath $realAdb) { & $realAdb kill-server 2>$null | Out-Null }

Write-Host ''
if ($failures.Count -gt 0) {
    Write-Host "$($failures.Count) check(s) failed:" -ForegroundColor Red
    $failures | ForEach-Object { Write-Host "  $_" -ForegroundColor Red }
    exit 1
}
Write-Host 'All setup checks passed.' -ForegroundColor Green
exit 0
