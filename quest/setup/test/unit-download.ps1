# Get-Download's allowance (review of run 18): every way of trying a
# download gets only what is left of it, and of the extras' 30 minutes. Run
# by run-tests.ps1: Get-Download and Get-ExtrasSeconds taken from setup.ps1
# as they are, the rest stood in for. A download that fails at once (nothing
# listens at 127.0.0.1:9) goes on to curl; the stand-in curl says the time
# it was given.

param([Parameter(Mandatory = $true)][string]$SetupPath)

$ast = [System.Management.Automation.Language.Parser]::ParseFile($SetupPath, [ref]$null, [ref]$null)
foreach ($name in @('Get-Download', 'Get-ExtrasSeconds')) {
    $f = $ast.Find({ param($a) $a -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $a.Name -eq $name }, $true)
    . ([scriptblock]::Create($f.Extent.Text))
}
function Set-Tls { }
function Write-Detail([string]$m) { }
function Test-KeyS { return $false }
function Invoke-Tool($exe, $toolArgs, $timeout, [switch]$Skippable) {
    $i = [Array]::IndexOf([string[]]$toolArgs, '--max-time')
    $script:curlSeconds = [int]$toolArgs[$i + 1]
    return @{ Code = 22; Out = ''; Err = '' }
}

$dest = Join-Path ([IO.Path]::GetTempPath()) 'dxx-reality-unit-download.part'
foreach ($elapsed in @(0, 1797, 1800)) {
    # The extras begun $elapsed seconds ago; this pack given 600 s.
    $script:ExtrasClock = [pscustomobject]@{ Elapsed = [TimeSpan]::FromSeconds($elapsed) }
    $script:curlSeconds = -1
    $ok = Get-Download 'http://127.0.0.1:9/pack.dxa' $dest 600 0 -Skippable
    if ($script:curlSeconds -ge 0) { Write-Output "clock ${elapsed}: curl given $($script:curlSeconds) s (result $ok)" }
    else { Write-Output "clock ${elapsed}: no curl (result $ok)" }
}
Remove-Item -LiteralPath $dest -Force -ErrorAction SilentlyContinue
