# Prepares the work folder of the tests (see README.md). Can be run again at
# any time: it only adds what is missing, or replaces what you give it.
#   setup.ps1 -MelonDS <melonDS.exe | melonDS zip>   copy melonDS into the work folder
#   setup.ps1 -Roms <folder>                         copy the ROMs the tests use (roms.txt)
#   setup.ps1                                        check what is there
param([string]$MelonDS = "", [string]$Roms = "")
. (Join-Path $PSScriptRoot "common.ps1")

"work folder: $Work"
foreach ($d in $Work, $Sd, $SnesDir, $OutDir, $BuildDir, $LocalTests, $RefsDir) { New-Item -ItemType Directory -Force $d | Out-Null }

# melonDS: a copy of its own, so that the tests never change your settings
if ($MelonDS) {
    if (Get-MelonProcess) { throw "melonDS ($MelonExe) is running: close it first." }
    New-Item -ItemType Directory -Force $MelonDir | Out-Null
    if ($MelonDS -match '\.zip$') {
        $tmp = Join-Path $Work "melonDS-unzip"
        Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
        Expand-Archive $MelonDS $tmp
        $exe = Get-ChildItem $tmp -Recurse -Filter melonDS.exe | Select-Object -First 1
        if (-not $exe) { throw "no melonDS.exe in $MelonDS" }
        Copy-Item (Join-Path $exe.DirectoryName "*") $MelonDir -Recurse -Force
        Remove-Item $tmp -Recurse -Force
    } else {
        Copy-Item (Join-Path (Split-Path $MelonDS) "*") $MelonDir -Recurse -Force -Exclude portable
    }
}
if (Test-Path $MelonExe) {
    # the "portable" folder next to the exe holds melonDS's configuration
    Set-MelonConfig $false
    "melonDS: $MelonExe"
} else {
    "melonDS: MISSING. Download a nightly build (see README.md), then: setup.ps1 -MelonDS <the zip or melonDS.exe>"
}

$cfg = Join-Path $Sd "snemul.cfg"
if (-not (Test-Path $cfg)) { Invoke-Py (Join-Path $AT "py\sdcard.py") cfg $Repo $Sd }
"snemul.cfg: $cfg"

if ($Roms) {
    if (-not (Test-Path $Roms)) { throw "no folder $Roms" }
    "ROMs from $Roms :"
    Invoke-Py (Join-Path $AT "py\sdcard.py") roms (Join-Path $AT "roms.txt") $Roms $SnesDir
}
$have = @(Get-ChildItem $SnesDir -File | Where-Object { $_.Extension -match $RomExt })
"ROMs on the SD card: $($have.Count)" + $(if ($have.Count) { " (" + (($have | ForEach-Object BaseName) -join ", ") + ")" } else { ". Add some: setup.ps1 -Roms <folder>" })

$srl = Join-Path $BuildDir "SNEmulDS.srl"
"build: " + $(if (Test-Path $srl) { $srl } else { "none yet (build.sh, or give -Srl <file.srl> to the scripts)" })

$ok = $false
try { Invoke-Py -c "import PIL" 2>&1 | Out-Null; $ok = ($LASTEXITCODE -eq 0) } catch { }
"python + Pillow: " + $(if ($ok) { "ok" } else { "MISSING (install Python 3, then: python -m pip install pillow)" })
