# Runs the same tests on two builds and puts their pictures side by side.
# No reference pictures needed.
#   compare.ps1 -A master.srl -B work\build\SNEmulDS.srl [test ...] [-Out name]
# Without a test name: the tests whose ROM is on the SD card.
# Per test: the share of the top screen that differs, per picture, and
# work\out\compare\<Out>\sheet_<test>.png (rows: pictures; A | B | difference in red).
# Two runs of the same build can differ a little (the sound processor runs on
# its own clock): run again before calling a difference a regression.
[CmdletBinding(PositionalBinding = $false)]
param([Parameter(Mandatory)][string]$A, [string]$B = "", [Parameter(ValueFromRemainingArguments)][string[]]$Names = @(),
      [string]$Out = "run")
. (Join-Path $PSScriptRoot "common.ps1")
Assert-Setup
$A = Get-Srl $A; $B = Get-Srl $B
$tests = if ($Names.Count) { $Names | ForEach-Object { Find-Test $_ } } else { Get-AllTests }
$root = Join-Path $OutDir "compare\$Out"
"A: $A`nB: $B"
foreach ($t in $tests) {
    $name = [IO.Path]::GetFileNameWithoutExtension($t)
    $script = Resolve-TestScript $t
    if ($null -eq $script) { continue }
    if (($script -match '^load ') -and -not (Test-Path ([IO.Path]::ChangeExtension($t, ".state")))) { continue }
    foreach ($side in @(@("A", $A), @("B", $B))) {
        & (Join-Path $AT "run.ps1") $t -Srl $side[1] -Out (Join-Path $root "$($side[0])\$name") -Quiet | Where-Object { $_ -match 'warning|exited|failed' }
    }
    Invoke-Py (Join-Path $AT "py\sheet.py") $root $name
}
