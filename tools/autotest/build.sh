#!/bin/bash
# Builds SnemulDS for the tests, in a copy of the repository (the build writes
# into release/ and the object folders: the working tree stays clean).
#   bash tools/autotest/build.sh [clean]          (Linux or WSL, with the TGDS toolchain)
# From Windows: wsl bash tools/autotest/build.sh
# Output: <work>/build/SNEmulDS.srl (DSi) and .nds, plus the ELF files with
# their symbols (for gdb), <work>/build/build.log.
# Settings (environment variables):
#   TGDS_GCC           toolchain folder (DEFAULT_GCC_PATH of the TGDS Makefiles)
#                      default /usr/arm-none-eabi/lib/newlib-nano-2.1-nds/6.2_2016q4/
#   SNEMULDS_BUILD     where the copy is built, default ~/.cache/snemulds-build
#   SNEMULDS_TEST_DIR  work folder (Windows path accepted under WSL), default tools/autotest/work
#   SRC                sources to build, default this repository
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=${SRC:-$(cd "$HERE/../.." && pwd)}
GCC=${TGDS_GCC:-/usr/arm-none-eabi/lib/newlib-nano-2.1-nds/6.2_2016q4/}
B=${SNEMULDS_BUILD:-$HOME/.cache/snemulds-build}
W=${SNEMULDS_TEST_DIR:-$HERE/work}
if [[ "$W" =~ ^[A-Za-z]: ]] && command -v wslpath >/dev/null; then W=$(wslpath "$W"); fi
OUT=$W/build
[ -d "$GCC" ] || { echo "error: no TGDS toolchain in $GCC (set TGDS_GCC)"; exit 1; }
command -v rsync >/dev/null || { echo "error: rsync is needed"; exit 1; }

# The TGDS Makefiles may call sudo: without a password-free sudo, run those commands as you.
if ! sudo -n true 2>/dev/null; then
  SHIM=$(mktemp -d); printf '#!/bin/bash\ncase "$1" in apt-get|apt) exit 0;; esac\nexec "$@"\n' > $SHIM/sudo
  chmod +x $SHIM/sudo; export PATH=$SHIM:$PATH
fi

mkdir -p "$B" "$OUT"
CHANGED=$(rsync -ai --delete --exclude .git --exclude 'tools/autotest/work' --exclude 'superfx/tests/build*' \
      --exclude 'arm7/build' --exclude 'arm9/build' --exclude 'PositionIndependentCode/*/build' \
      --exclude 'common/templateCode' --exclude 'release' \
      "$SRC/" "$B/")
mkdir -p "$B/release/arm7dldi-ntr" "$B/release/arm7dldi-twl"
cd "$B"
# gsu_ds.c includes superfx/gsu.c, which the Makefile does not see
rm -f arm9/build/gsu_ds.o arm9/build/gsu.o
# OBJSTRIP=true: keep the symbols in the ELF files
MK="make TGDS_ENV=linux DEFAULT_GCC_PATH=$GCC OBJSTRIP=true"
# The Makefiles do not track headers: rebuild everything when one has changed.
if echo "$CHANGED" | grep -qE '\.(h|inc|ld|lds)$'; then
  echo "a header changed: full rebuild"; set -- clean
fi
[ "${1:-}" = "clean" ] && { $MK clean >/dev/null 2>&1; rm -rf arm9/build arm7/build; }
$MK -j"$(nproc)" > "$OUT/build.log" 2>&1
st=$?
grep -n -E 'error:|undefined reference|\*\*\*' "$OUT/build.log" | head -40
rm -f "$OUT/SNEmulDS.srl" "$OUT/SNEmulDS.nds"
cp release/arm7dldi-ntr/SNEmulDS.nds release/arm7dldi-twl/SNEmulDS.srl "$OUT/" 2>/dev/null || { echo "error: no SNEmulDS.srl built"; st=98; }
find arm9 arm7 -maxdepth 1 -name '*.elf' -exec cp {} "$OUT/" \;
# The ARM7 stack (sp_USR, growing down) starts right after the program: too
# little room shows up as random failures (SD card, sound).
E=arm7/arm7-nonstripped_dsi.elf
if [ -f $E ]; then
  sym() { readelf -sW $E | awk -v n=$1 '$8==n {print "0x"$2; exit}'; }
  left=$(( $(sym sp_USR) - $(sym __fini_end__) ))
  echo "ARM7 stack room: $left bytes"
  [ $left -lt 700 ] && { echo "error: ARM7 stack room too small (700 bytes wanted)"; st=99; }
fi
ls -l "$OUT"/SNEmulDS.srl 2>/dev/null
echo "make exit $st"
exit $st
