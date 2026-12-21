# Turns the last play.ps1 session of a game into a test:
#   record.ps1 ZELDA [-Name rec_ZELDA] [-Session folder] [-Srl file.srl]
# writes work\tests\<Name>.txt (replay script: the joypad of the session,
# frame by frame, then a picture at the end) and <Name>.expected (the
# checksums logged during the session), then replays it once and keeps its
# last picture as the reference (work\refs\<Name>). Look at that picture
# (work\out\check\record\<Name>\): it must show where you stopped playing.
# A state loaded or saved from the SnemulDS menu cannot be replayed: the
# replay stops just before the first one.
param([Parameter(Mandatory)][string]$Game, [string]$Name = "", [string]$Session = "", [string]$Srl = "")
. (Join-Path $PSScriptRoot "common.ps1")
if (-not $Name) { $Name = "rec_$Game" }
if (-not $Session) {
    $Session = Get-ChildItem (Join-Path $OutDir "play\$Game") -Directory -ErrorAction SilentlyContinue |
               Sort-Object Name | Select-Object -Last 1 | ForEach-Object FullName
}
if (-not $Session -or -not (Test-Path (Join-Path $Session "melon.log"))) { throw "No play.ps1 session of $Game" }
$t = Join-Path $LocalTests $Name
New-Item -ItemType Directory -Force $LocalTests | Out-Null
Invoke-Py (Join-Path $AT "py\rec2script.py") (Join-Path $Session "melon.log") (Join-Path $Session "session.txt") "$t.txt"
Select-String -Path (Join-Path $Session "melon.log") -Pattern '^(HASH|INPUT) ' | ForEach-Object { $_.Line } |
    Set-Content "$t.expected" -Encoding ascii
& (Join-Path $AT "check.ps1") $Name -Srl $Srl -Out record -Update
"test: $t.txt   reference: $(Join-Path $RefsDir $Name)"
