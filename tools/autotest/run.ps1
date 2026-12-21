# Runs one test script in melonDS. No keyboard input, no window focus needed.
#   run.ps1 <test> [-Srl file.srl] [-Out name] [-State file] [-Seconds n] [-RealSpeed] [-Keep] [-Grep regex]
# <test>: a path, or a name looked up in work\tests then tools\autotest\tests.
# The script goes to the SD card as autotest.txt (format: see README.md and
# arm9/source/autotest.c). SnemulDS loads the ROM it names and plays its input.
# Results in work\out\<name>: f<frame>_<shot>.png (256x384, both DS screens),
# melon.log (debug output of SnemulDS), save states written by the test.
#   -Srl        the build to test (default: work\build\SNEmulDS.srl)
#   -State      save state for a "load N" line (default: <test>.state next to the test)
#   -RealSpeed  60 fps instead of as fast as possible (the results are the same,
#               frames are counted by the emulated SNES)
#   -Keep       leave melonDS open at the end
[CmdletBinding(PositionalBinding = $false)]
param([Parameter(Mandatory, Position = 0)][string]$Test, [string]$Srl = "", [string]$Out = "", [string]$State = "",
      [int]$Seconds = 0, [switch]$RealSpeed, [switch]$Keep, [string]$Grep = "AUTOTEST|ARM9: |ARM7: ", [int]$Lines = 40,
      [switch]$Quiet)
. (Join-Path $PSScriptRoot "common.ps1")
Assert-Setup
$Test = Find-Test $Test
$Srl = Get-Srl $Srl
if (Get-MelonProcess) { throw "melonDS ($MelonExe) is already running: close it first." }
$script = Resolve-TestScript $Test
if ($null -eq $script) { throw "The ROM named by $Test is not in $SnesDir (setup.ps1 -Roms <folder>)" }
$name = [IO.Path]::GetFileNameWithoutExtension($Test)
if (-not $Out) { $Out = $name }
if (-not [IO.Path]::IsPathRooted($Out)) { $Out = Join-Path $OutDir $Out }
if (-not $State) { $State = [IO.Path]::ChangeExtension($Test, ".state") }
if (-not $Seconds) { $Seconds = Get-TimeLimit $script }

if (Test-Path $Out) { Remove-Item (Join-Path $Out "*.png"), (Join-Path $Out "*.sm?"), (Join-Path $Out "melon.*") -ErrorAction SilentlyContinue }
New-Item -ItemType Directory -Force $Out | Out-Null
Restore-Slots        # left by an interrupted run
Copy-Item $Srl (Join-Path $Sd "SNEmulDS.srl") -Force
$at = Join-Path $Sd "autotest.txt"
[IO.File]::WriteAllLines($at, [string[]]$script)
Touch-File $at
try {
    Lend-Slots $script $State
    Invoke-Melon (Join-Path $Sd "SNEmulDS.srl") $Out $Seconds $RealSpeed.IsPresent $Keep.IsPresent |
        Where-Object { -not $Quiet -or $_ -notmatch '^shot ' }
    Collect-Slots $script $Out
} finally {
    if (-not $Keep) {
        Restore-Slots
        Remove-Item $at -ErrorAction SilentlyContinue    # without it SnemulDS starts on its ROM list
    }
}
if (-not $Quiet) {
    Select-String -Path (Join-Path $Out "melon.log") -Pattern $Grep | Select-Object -First $Lines | ForEach-Object { $_.Line }
    "results: $Out"
}
