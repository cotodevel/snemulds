# Runs tests and compares their pictures with the reference pictures.
#   check.ps1 [test ...] [-Srl file.srl] [-Out name] [-Update] [-Add]
# Without a name: every test of work\tests and tools\autotest\tests whose ROM
# is on the SD card (a test with a "# known failure: ..." line only runs when
# named). Tests are named by file name, with or without .txt.
#   -Update  the pictures of this run become the references (work\refs\<test>):
#            make them with a build you trust (e.g. master), then look at them
#   -Add     keep the pictures that differ as more references (after looking:
#            a game can be one frame off when started from a save state)
# Per test: OK / DIFF / FAIL (did not finish, crash) / NO REF and, per picture, the share
# of the top screen that differs / of its worst 32x32 block, in %.
# Side by side: work\out\check\<Out>\<test>\compare.png (references above).
# A recorded session (record.ps1) also gets a checksum line: the first frame
# where SNES memory differs from the session (information only: sound timing
# can move a replay a little without any bug).
[CmdletBinding(PositionalBinding = $false)]
param([Parameter(ValueFromRemainingArguments)][string[]]$Names = @(), [string]$Srl = "", [string]$Out = "run",
      [switch]$Update, [switch]$Add)
. (Join-Path $PSScriptRoot "common.ps1")
Assert-Setup
$Srl = Get-Srl $Srl
$tests = if ($Names.Count) { $Names | ForEach-Object { Find-Test $_ } } else { Get-AllTests }
"build: $Srl"
$count = @{ OK = 0; DIFF = 0; FAIL = 0; 'NO REF' = 0 }
foreach ($t in $tests) {
    $name = [IO.Path]::GetFileNameWithoutExtension($t)
    $known = Select-String -Path $t -Pattern '^# known failure: (.*)' | Select-Object -First 1
    if ($known -and -not $Names.Count) { "{0,-22}       skipped, known failure: {1}" -f $name, $known.Matches[0].Groups[1].Value; continue }
    $script = Resolve-TestScript $t
    if ($null -eq $script) { if ($Names.Count) { "{0,-22}       no ROM" -f $name }; continue }
    if (($script -match '^load ') -and -not (Test-Path ([IO.Path]::ChangeExtension($t, ".state")))) { "{0,-22}       no save state ({1})" -f $name, [IO.Path]::ChangeExtension($t, ".state"); continue }
    $t0 = Get-Date
    $dir = Join-Path $OutDir "check\$Out\$name"
    & (Join-Path $AT "run.ps1") $t -Srl $Srl -Out $dir -Quiet | Where-Object { $_ -match 'warning|exited|failed' }
    $mode = if ($Update) { "update" } elseif ($Add) { "add" } else { "" }
    $r = Invoke-Py (Join-Path $AT "py\compare.py") $dir (Join-Path $RefsDir $name) $mode
    $exp = [IO.Path]::ChangeExtension($t, ".expected")
    if ((Test-Path $exp) -and -not $Update) {
        $h = Invoke-Py (Join-Path $AT "py\hashcmp.py") $exp (Join-Path $dir "melon.log") | Select-Object -Last 1
        $r = "$r | checksums: $h"
    }
    "{0,-22} {1,4:N0}s  {2}" -f $name, ((Get-Date) - $t0).TotalSeconds, $r
    foreach ($k in 'OK', 'DIFF', 'FAIL', 'NO REF') { if ("$r" -like "$k*") { $count[$k]++ } }
}
if (-not $Update -and -not $Add) { "{0} OK, {1} DIFF, {2} FAIL, {3} without references   (pictures: {4})" -f $count.OK, $count.DIFF, $count.FAIL, $count['NO REF'], (Join-Path $OutDir "check\$Out") }
