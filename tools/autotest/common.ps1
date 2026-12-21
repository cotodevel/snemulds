# Shared paths and helpers, dot-sourced by the other scripts of this folder.
#
# Everything the tests write lives in one work folder:
#   tools\autotest\work         (default; ignored by git)
#   or the folder named by the environment variable SNEMULDS_TEST_DIR
# Layout of the work folder (setup.ps1 creates it):
#   melonDS\melonDS.exe         a copy of melonDS used only by the tests
#   melonDS\portable\           its configuration (portable mode)
#   sd\                         the DSi SD card: SNEmulDS.srl, snemul.cfg, snes\<ROMs>
#   dsisd.bin                   melonDS's image of that SD card
#   build\SNEmulDS.srl          the build under test (build.sh writes it here)
#   tests\                      your own test scripts, save states, recorded sessions
#   refs\<test>\                reference pictures (check.ps1 -Update)
#   out\                        results of the runs

$ErrorActionPreference = "Stop"
$AT = $PSScriptRoot
$Repo = (Resolve-Path (Join-Path $AT "..\..")).Path
$Work = if ($env:SNEMULDS_TEST_DIR) { $env:SNEMULDS_TEST_DIR } else { Join-Path $AT "work" }
$Sd = Join-Path $Work "sd"
$SnesDir = Join-Path $Sd "snes"
$MelonDir = Join-Path $Work "melonDS"
$MelonExe = Join-Path $MelonDir "melonDS.exe"
$Toml = Join-Path $MelonDir "portable\melonDS.toml"
$OutDir = Join-Path $Work "out"
$BuildDir = Join-Path $Work "build"
$LocalTests = Join-Path $Work "tests"
$RepoTests = Join-Path $AT "tests"
$RefsDir = Join-Path $Work "refs"
$Stash = Join-Path $Work "stash"
$RomExt = '^\.(smc|sfc|fig|swc)$'

function Invoke-Py {
    # python 3 with Pillow: "python" (python.org, Microsoft Store) or the "py" launcher
    if (Get-Command python -ErrorAction SilentlyContinue) { & python @args }
    elseif (Get-Command py -ErrorAction SilentlyContinue) { & py -3 @args }
    else { throw "Python 3 not found (install it, then: python -m pip install pillow)" }
}

function Assert-Setup {
    if (-not (Test-Path $MelonExe)) { throw "No melonDS in $MelonDir. Run setup.ps1 first (see README.md)." }
    if (-not (Test-Path (Join-Path $Sd "snemul.cfg"))) { throw "No snemul.cfg on the SD card. Run setup.ps1 first." }
}

# Our copy of melonDS, if it runs: one run at a time per work folder.
function Get-MelonProcess {
    $me = [IO.Path]::GetFullPath($MelonExe)
    @(Get-Process melonDS -ErrorAction SilentlyContinue | Where-Object { $_.Path -and ([IO.Path]::GetFullPath($_.Path) -eq $me) })
}

function Get-Srl([string]$Srl) {
    if (-not $Srl) { $Srl = Join-Path $BuildDir "SNEmulDS.srl" }
    if (-not (Test-Path $Srl)) { throw "No build: $Srl (run build.sh, or give -Srl <file.srl>)" }
    (Resolve-Path $Srl).Path
}

# A test by name: a path, or <name>[.txt] in work\tests then in tools\autotest\tests.
function Find-Test([string]$Name) {
    if (Test-Path $Name -PathType Leaf) { return (Resolve-Path $Name).Path }
    foreach ($d in $LocalTests, $RepoTests) {
        foreach ($n in $Name, "$Name.txt") {
            $p = Join-Path $d $n
            if (Test-Path $p -PathType Leaf) { return (Resolve-Path $p).Path }
        }
    }
    throw "No test '$Name' (looked in $LocalTests and $RepoTests)"
}

function Get-AllTests {
    $seen = @{}
    foreach ($d in $LocalTests, $RepoTests) {
        foreach ($f in @(Get-ChildItem (Join-Path $d "*.txt") -ErrorAction SilentlyContinue | Sort-Object Name)) {
            if (-not $seen.ContainsKey($f.BaseName)) { $seen[$f.BaseName] = $f.FullName }
        }
    }
    $seen.Keys | Sort-Object | ForEach-Object { $seen[$_] }
}

# Script lines with the "rom" line pointing at a file of sd\snes: a test names
# MARIO.SMC, the file may be MARIO.SFC. Returns $null if the ROM is missing.
function Resolve-TestScript([string]$Test) {
    $lines = @(Get-Content $Test)
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match '^rom\s+0:/snes/(.+?)\s*$') {
            $base = [IO.Path]::GetFileNameWithoutExtension($Matches[1])
            $f = Get-ChildItem $SnesDir -File -ErrorAction SilentlyContinue |
                 Where-Object { $_.BaseName -ieq $base -and $_.Extension -match $RomExt } | Select-Object -First 1
            if (-not $f) { return $null }
            $lines[$i] = "rom 0:/snes/$($f.Name)"
        }
    }
    , $lines
}

function Get-TestGame([string[]]$Lines) {
    $rom = $Lines | Where-Object { $_ -match '^rom ' } | Select-Object -First 1
    if ($rom) { [IO.Path]::GetFileNameWithoutExtension($rom.Substring(4).Trim()) }
}

# Time limit of a run, in seconds: melonDS runs well above 25 SNES frames a
# second, each shot holds the emulation 3 DS seconds, a "reboots" boot that
# hangs is given three times its frames.
function Get-TimeLimit([string[]]$Lines) {
    $m = 0; $shots = 0
    foreach ($l in $Lines) {
        if ($l -match '^(\d+)\s') { $m = [Math]::Max($m, [int]$Matches[1]) }
        if ($l -match '^\d+ shot ') { $shots++ }
        if ($l -match '^reboots (\d+) (\d+)') { $m = [Math]::Max($m, 180 + 3 * [int]$Matches[1] * ([int]$Matches[2] + 60)) }
    }
    [Math]::Max(60, [int]($m / 25) + 3 * $shots + 30)
}

# melonDS sees sd\ through its SD image: a file is synced by its date, and a
# copied file keeps the date of its source.
function Touch-File([string]$Path) { (Get-Item $Path).LastWriteTime = Get-Date }

# ---- melonDS configuration ----

# Sets keys of a TOML file, keeps every other line. $Settings: ordered table
# section -> ordered table key -> value as written in TOML ('' = top level).
function Set-TomlValues([string]$Path, $Settings) {
    $lines = New-Object 'System.Collections.Generic.List[string]'
    if (Test-Path $Path) { foreach ($l in Get-Content $Path) { $lines.Add($l) } }
    foreach ($sec in $Settings.Keys) {
        foreach ($k in $Settings[$sec].Keys) {
            $v = $Settings[$sec][$k]; $cur = ''; $start = -1; $found = $false
            for ($i = 0; $i -lt $lines.Count; $i++) {
                if ($lines[$i] -match '^\s*\[([^\]]+)\]\s*$') { $cur = $Matches[1]; if ($cur -eq $sec) { $start = $i }; continue }
                if ($cur -eq $sec -and $lines[$i] -match ('^\s*' + [regex]::Escape($k) + '\s*=')) { $lines[$i] = "$k = $v"; $found = $true; break }
            }
            if ($found) { continue }
            if ($sec -eq '') { $lines.Insert(0, "$k = $v") }
            elseif ($start -ge 0) { $lines.Insert($start + 1, "$k = $v") }
            else { $lines.Add(""); $lines.Add("[$sec]"); $lines.Add("$k = $v") }
        }
    }
    New-Item -ItemType Directory -Force (Split-Path $Path) | Out-Null
    [IO.File]::WriteAllLines($Path, $lines)
}

# What the tests need from melonDS. Set before each start: melonDS rewrites
# its configuration when it quits. Keys, sound and the rest stay as you set them.
function Set-MelonConfig([bool]$RealSpeed) {
    $q = { param($p) '"' + ($p -replace '\\', '/') + '"' }
    $s = [ordered]@{
        ''                 = [ordered]@{ LimitFPS = $(if ($RealSpeed) { 'true' } else { 'false' }); PauseLostFocus = 'false'; AudioSync = 'false' }
        'Emu'              = [ordered]@{ ConsoleType = '1'; DirectBoot = 'true'; ExternalBIOSEnable = 'false' }   # DSi, built-in BIOS
        'DSi'              = [ordered]@{ ExternalBIOSEnable = 'false' }
        'DSi.SD'           = [ordered]@{ Enable = 'true'; FolderSync = 'true'; ReadOnly = 'false'; ImageSize = '3'
                                         FolderPath = (& $q $Sd); ImagePath = (& $q (Join-Path $Work "dsisd.bin")) }
        'DLDI'             = [ordered]@{ Enable = 'false' }
        'JIT'              = [ordered]@{ Enable = 'false' }
        # melonDS 1.1 crashes at boot when its configuration has no [Instance0] table
        'Instance0'        = [ordered]@{ EnableCheats = 'false' }
        # screenshots: both screens stacked, no gap, no smoothing, no messages over the picture
        'Instance0.Window0' = [ordered]@{ ScreenLayout = '0'; ScreenRotation = '0'; ScreenSizing = '0'; ScreenGap = '0'
                                          ScreenSwap = 'false'; IntegerScaling = 'false'; ScreenAspectTop = '0'
                                          ScreenAspectBot = '0'; ScreenFilter = 'false'; ShowOSD = 'false' }
    }
    Set-TomlValues $Toml $s
}

# ---- window capture ----

if (-not ("SnemulCap" -as [type])) {
    Add-Type -ReferencedAssemblies System.Drawing @"
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class SnemulCap {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
  [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int hh, uint flags);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();

  // A window wider than the two stacked screens: black margins on both
  // sides, used below to find where the screens start.
  public static void Resize(IntPtr h, int w, int hh) { SetWindowPos(h, IntPtr.Zero, 0, 0, w, hh, 0x0016); }

  public static Bitmap Window(IntPtr h) {
    RECT c; GetClientRect(h, out c);
    if (c.R < 16 || c.B < 16) return null;
    Bitmap b = new Bitmap(c.R, c.B, PixelFormat.Format32bppArgb);
    using (Graphics g = Graphics.FromImage(b)) { IntPtr dc = g.GetHdc(); PrintWindow(h, dc, 3); g.ReleaseHdc(dc); }
    return b;
  }

  static bool Black(Color p) { return p.R < 8 && p.G < 8 && p.B < 8; }

  // The two DS screens (256x384, top screen above) at their own resolution:
  // melonDS scales them without smoothing, the centre of each scaled pixel
  // gives the DS pixel. Null when the layout is not the expected one.
  public static Bitmap Screens(Bitmap w) {
    int m = -1;
    for (int y = 0; y < w.Height / 3; y++)
      if (Black(w.GetPixel(0, y)) && Black(w.GetPixel(w.Width - 1, y))) { m = y; break; }
    if (m < 0) return null;
    double s = (w.Height - m) / 384.0, x0 = (w.Width - 256 * s) / 2;
    if (s < 1 || x0 < 1) return null;
    Bitmap o = new Bitmap(256, 384, PixelFormat.Format24bppRgb);
    for (int j = 0; j < 384; j++)
      for (int i = 0; i < 256; i++)
        o.SetPixel(i, j, w.GetPixel((int)(x0 + (i + 0.5) * s), (int)(m + (j + 0.5) * s)));
    return o;
  }
}
"@
}
[SnemulCap]::SetProcessDPIAware() | Out-Null

# Saves <Out>\<Name>.png: the two DS screens, 256x384. If they cannot be
# found, the whole window as <Name>_window.png.
function Save-Shot([IntPtr]$Hwnd, [string]$Out, [string]$Name) {
    $w = [SnemulCap]::Window($Hwnd)
    if (-not $w) { Write-Output "shot $Name failed (no window)"; return }
    try {
        $s = [SnemulCap]::Screens($w)
        if ($s) { $f = Join-Path $Out "$Name.png"; $s.Save($f); $s.Dispose() }
        else { $f = Join-Path $Out "${Name}_window.png"; $w.Save($f); Write-Output "warning: DS screens not found in the window, saved it whole" }
        Write-Output "shot $f"
    } finally { $w.Dispose() }
}

# ---- one run of melonDS ----

# Starts melonDS on $Rom, takes the screenshots SnemulDS asks for ("AUTOTEST
# shot <name> frame <n>" on its debug output, saved as f<n>_<name>.png),
# stops at "AUTOTEST end" or after $Seconds. Log: <Out>\melon.log.
function Invoke-Melon([string]$Rom, [string]$Out, [int]$Seconds, [bool]$RealSpeed, [bool]$Keep) {
    Set-MelonConfig $RealSpeed
    New-Item -ItemType Directory -Force $Out | Out-Null
    $log = Join-Path $Out "melon.log"
    $p = Start-Process $MelonExe -ArgumentList "`"$Rom`"" -PassThru -RedirectStandardOutput $log -RedirectStandardError (Join-Path $Out "melon.err")
    $h = [IntPtr]::Zero
    for ($i = 0; $i -lt 100 -and $h -eq [IntPtr]::Zero; $i++) { Start-Sleep -Milliseconds 100; $p.Refresh(); $h = $p.MainWindowHandle }
    if ($h -eq [IntPtr]::Zero) { throw "melonDS did not open its window" }
    [SnemulCap]::Resize($h, 960, 720)
    $t0 = Get-Date; $pos = 0; $done = $false
    while (-not $done) {
        if (((Get-Date) - $t0).TotalSeconds -ge $Seconds) { Write-Output "time limit ($Seconds s) reached"; break }
        if ($p.HasExited) { Write-Output "melonDS exited early"; break }
        try {
            $fs = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
            try {
                if ($fs.Length -gt $pos) {
                    $fs.Seek($pos, 'Begin') | Out-Null
                    $buf = New-Object byte[] ($fs.Length - $pos); $n = $fs.Read($buf, 0, $buf.Length)
                    $txt = [Text.Encoding]::ASCII.GetString($buf, 0, $n)
                    $cut = $txt.LastIndexOf("`n")
                    if ($cut -ge 0) {
                        $pos += $cut + 1
                        foreach ($l in $txt.Substring(0, $cut).Split("`n")) {
                            if ($l -match 'AUTOTEST shot (\S+) frame (\d+)') { Save-Shot $h $Out ("f{0}_{1}" -f $Matches[2], $Matches[1]) }
                            elseif ($l -match 'AUTOTEST end') { $done = $true }
                        }
                    }
                }
            } finally { $fs.Close() }
        } catch [IO.IOException] { }
        Start-Sleep -Milliseconds 100
    }
    if (-not $p.HasExited) { Save-Shot $h $Out "last" }
    if (-not $Keep -and -not $p.HasExited) {
        # close the window: melonDS writes the SD image back to sd\ when it quits
        $p.CloseMainWindow() | Out-Null
        if (-not $p.WaitForExit(15000)) { Stop-Process -Id $p.Id -Force }
    }
}

# ---- save state slots ----
# Slots 0-7 of a game (<GAME>.sm0 .. .sm7 next to the ROM) belong to whoever
# plays with play.ps1. A test borrows the slots its script names ("load N",
# "<frame> save N"): your files wait in work\stash and come back after the
# run, or at the next start if the run was interrupted.

function Restore-Slots {
    $list = Join-Path $Stash "borrowed.txt"
    if (-not (Test-Path $Stash)) { return }
    $back = @()
    foreach ($f in @(Get-ChildItem (Join-Path $Stash "*.sm?"))) {
        $dst = Join-Path $SnesDir $f.Name
        if (-not (Test-Path $dst)) { Move-Item $f.FullName $dst; Touch-File $dst; $back += $f.Name }
    }
    if (-not (Test-Path $list)) { return }
    foreach ($n in @(Get-Content $list | Where-Object { $_ })) {
        $dst = Join-Path $SnesDir $n
        if ((Test-Path $dst) -and $n -notin $back) { Remove-Item $dst }     # the test's copy
        if (Test-Path (Join-Path $Stash $n)) { Move-Item (Join-Path $Stash $n) $dst; Touch-File $dst }
    }
    Remove-Item $list
}

# $State: the file to put in the slot of "load N" (default: <test>.state next to the test).
function Lend-Slots([string[]]$Lines, [string]$State) {
    $game = Get-TestGame $Lines
    if (-not $game) { return }
    $load = @($Lines | ForEach-Object { if ($_ -match '^load (\d+)') { $Matches[1] } })
    $save = @($Lines | ForEach-Object { if ($_ -match '^\d+ save (\d+)') { $Matches[1] } })
    $names = @($load + $save | Select-Object -Unique | ForEach-Object { "$game.sm$_" })
    if (-not $names.Count) { return }
    if ($load.Count -and -not (Test-Path $State)) { throw "'load $($load[0])' needs a save state: $State" }
    New-Item -ItemType Directory -Force $Stash | Out-Null
    foreach ($n in $names) {      # moved first, listed one by one: an interruption loses nothing
        if (Test-Path (Join-Path $SnesDir $n)) { Move-Item (Join-Path $SnesDir $n) (Join-Path $Stash $n) }
        Add-Content (Join-Path $Stash "borrowed.txt") $n -Encoding ascii
    }
    if ($load.Count) { $dst = Join-Path $SnesDir "$game.sm$($load[0])"; Copy-Item $State $dst; Touch-File $dst }
}

# States written by the test ("<frame> save N") are copied to its output folder.
function Collect-Slots([string[]]$Lines, [string]$Out) {
    $game = Get-TestGame $Lines
    foreach ($n in @($Lines | ForEach-Object { if ($_ -match '^\d+ save (\d+)') { "$game.sm$($Matches[1])" } })) {
        if (Test-Path (Join-Path $SnesDir $n)) { Copy-Item (Join-Path $SnesDir $n) (Join-Path $Out $n) -Force }
    }
}
