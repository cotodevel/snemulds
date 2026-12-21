# Plays a SNES game in SnemulDS (melonDS, DSi mode, real speed).
#   play.ps1                 menu of the ROMs on the SD card
#   play.ps1 ZELDA           boots that ROM directly
#   play.ps1 -List           the ROM list of SnemulDS itself
#   play.ps1 ZELDA -Srl other.srl
# Keys: those of melonDS (Config > Input and hotkeys in its window; they are
# kept). Close the window to quit.
# Every change of the joypad is logged (work\out\play\<GAME>\<date>\melon.log).
# On exit the session can become a test of the game (record.ps1): its replay
# must end on the same picture.
param([string]$Game = "", [string]$Srl = "", [switch]$List)
. (Join-Path $PSScriptRoot "common.ps1")
Assert-Setup
$Srl = Get-Srl $Srl
$roms = @(Get-ChildItem $SnesDir -File | Where-Object { $_.Extension -match $RomExt } | Sort-Object Name)
if (-not $roms.Count -and -not $List) { throw "No ROM in $SnesDir (setup.ps1 -Roms <folder>)" }
if (-not $Game -and -not $List) {
    for ($i = 0; $i -lt $roms.Count; $i++) { "{0,3}  {1}" -f ($i + 1), $roms[$i].BaseName }
    $c = Read-Host "Game number (Enter = ROM list of SnemulDS)"
    if ($c -match '^\d+$' -and [int]$c -ge 1 -and [int]$c -le $roms.Count) { $Game = $roms[[int]$c - 1].BaseName }
}
$rom = $null
if ($Game) {
    $rom = $roms | Where-Object { $_.BaseName -ieq $Game } | Select-Object -First 1
    if (-not $rom) { throw "Unknown game '$Game'. On the SD card: " + (($roms | ForEach-Object BaseName) -join ", ") }
}
if (Get-MelonProcess) { throw "melonDS ($MelonExe) is already running: close it first." }
Restore-Slots        # save states lent to a test that was interrupted

Copy-Item $Srl (Join-Path $Sd "SNEmulDS.srl") -Force
$at = Join-Path $Sd "autotest.txt"
if ($rom) {
    # a script with only a "rom" line: direct boot, no scripted input
    [IO.File]::WriteAllLines($at, [string[]]@("rom 0:/snes/$($rom.Name)")); Touch-File $at
} else {
    Remove-Item $at -ErrorAction SilentlyContinue
}
Set-MelonConfig $true
$name = if ($rom) { $rom.BaseName } else { "list" }
$out = Join-Path $OutDir ("play\$name\" + (Get-Date -Format "yyyyMMdd-HHmmss"))
New-Item -ItemType Directory -Force $out | Out-Null
# what record.ps1 needs to turn the session into a test
[IO.File]::WriteAllLines((Join-Path $out "session.txt"), [string[]]@($(if ($rom) { "rom 0:/snes/$($rom.Name)" } else { "# started from the ROM list: not replayable" })))
"$name   build: $Srl   log: $out\melon.log"
$p = Start-Process $MelonExe -ArgumentList "`"$(Join-Path $Sd 'SNEmulDS.srl')`"" -PassThru `
        -RedirectStandardOutput (Join-Path $out "melon.log") -RedirectStandardError (Join-Path $out "melon.err")
$p.WaitForExit()
Remove-Item $at -ErrorAction SilentlyContinue     # next start: ROM list
"melonDS closed."
if ($rom -and (Select-String -Path (Join-Path $out "melon.log") -Pattern '^INPUT ' -Quiet)) {
    $k = Read-Host "Keep this session as a test of $name (record.ps1 $name)? (y/N)"
    if ($k -match '^[yYoO]') { & (Join-Path $AT "record.ps1") $rom.BaseName -Srl $Srl }
}
