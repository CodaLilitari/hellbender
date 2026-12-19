#!/bin/bash
# Linux setup: the same steps as Setup.cmd, built as a native Linux program
# (build-linux.sh, pcrecomp's win32hle: no Wine).
#
#   ./setup.sh --game-dir DIR  # your Hellbender folder (HELLBEND.EXE, system/GAME.POD)
#   ./setup.sh                 # game/ already there, or asks
#   ./setup.sh --force         # redo every step
#
# It links game/ to your folder (nothing is copied; the game keeps its
# settings there), clones pcrecomp beside this folder if it is missing,
# catalogs and lifts HELLBEND.EXE, builds build-linux/hellbender, and leaves
# Hellbender.sh here. A rerun skips the finished steps.
set -eo pipefail
cd "$(dirname "$0")"
ROOT=$PWD
FORCE=0 YES=0
GAME_ARG=""
while [ $# -gt 0 ]; do
  case "$1" in
    --force) FORCE=1 ;;
    --yes) YES=1 ;;
    --game-dir) GAME_ARG=$2; shift ;;
    *) echo "usage: ./setup.sh [--game-dir DIR] [--force] [--yes]" >&2; exit 2 ;;
  esac
  shift
done
say()  { printf '%s\n' "$*"; }
STEP=0 STEPS=5
step() { STEP=$((STEP + 1)); printf '\n\033[36m[%d/%d] %s\033[0m\n' "$STEP" "$STEPS" "$*"; }
fail() { printf '\n\033[31mSetup stopped: %s\033[0m\n' "$*" >&2; exit 1; }

step "Checking the tools"
need=()
for t in python3 gcc cmake ninja pkg-config git; do command -v $t >/dev/null || need+=("$t"); done
python3 -c 'import pefile, capstone' 2>/dev/null || need+=("python3-pefile python3-capstone")
echo 'int main(void){return 0;}' | gcc -m32 -x c - -o /dev/null 2>/dev/null || need+=("gcc-multilib")
PKG_CONFIG_PATH=/usr/lib/i386-linux-gnu/pkgconfig:/usr/lib32/pkgconfig pkg-config --exists sdl2 SDL2_ttf \
  || need+=("SDL2 and SDL2_ttf for i386")
if [ ${#need[@]} -gt 0 ]; then
  say "  Missing: ${need[*]}"
  say "  Debian, Ubuntu: sudo dpkg --add-architecture i386 && sudo apt update"
  say "                  sudo apt install gcc-multilib cmake ninja-build pkg-config git python3 python3-pefile python3-capstone \\"
  say "                       fonts-liberation libsdl2-dev:i386 libsdl2-ttf-dev:i386"
  say "  Fedora: sudo dnf install gcc cmake ninja-build git python3-pefile python3-capstone glibc-devel.i686 SDL2-devel.i686 SDL2_ttf-devel.i686"
  say "  Arch: sudo pacman -S gcc cmake ninja git python-pefile python-capstone lib32-sdl2 lib32-sdl2_ttf (multilib)"
  fail "install those, then run ./setup.sh again."
fi

# The toolkit: PCRECOMP, else ../pcrecomp (cloned there if it is missing).
PCRECOMP=${PCRECOMP:-$(cd .. && pwd)/pcrecomp}
PCRECOMP_URL=${PCRECOMP_URL:-https://github.com/CodaLilitari/pcrecomp}
PCRECOMP_BRANCH=${PCRECOMP_BRANCH:-hellbender-linux-needs}
if [ ! -d "$PCRECOMP/runtime/win32hle" ]; then
  say "  cloning pcrecomp ($PCRECOMP_URL @ $PCRECOMP_BRANCH) into $PCRECOMP"
  git clone -q --depth 1 -b "$PCRECOMP_BRANCH" "$PCRECOMP_URL" "$PCRECOMP" || fail "could not clone pcrecomp into $PCRECOMP"
fi
grep -q u_TranslateMDISysAccel "$PCRECOMP/runtime/win32hle/user32.c" \
  && grep -q wout_retire "$PCRECOMP/runtime/win32hle/winmm.c" \
  && grep -q hle_ui_present_frame "$PCRECOMP/runtime/win32hle/ui_paint.c" \
  && grep -q hle_smack_register "$PCRECOMP/runtime/win32hle/smack.c" \
  && grep -q hle_dplay1_set_bind "$PCRECOMP/runtime/win32hle/dplay1_sp.c" \
  && grep -q cdda_open "$PCRECOMP/runtime/cdda/cdda.c" \
  || fail "$PCRECOMP is missing required win32hle/cdda support (ui_paint, smack, dplay1_sp, cdda): update to $PCRECOMP_BRANCH or set PCRECOMP"
export PCRECOMP
say "  pcrecomp: $PCRECOMP"

step "Finding Hellbender"
is_hb() { [ -f "$1/HELLBEND.EXE" ] && { [ -f "$1/system/GAME.POD" ] || [ -f "$1/SYSTEM/GAME.POD" ] || [ -f "$1/GAME.POD" ]; }; }
if ! is_hb game || [ -n "$GAME_ARG" ]; then
  found=$GAME_ARG
  if [ -z "$found" ] && [ "$YES" = 0 ]; then read -r -p "  Where is Hellbender? The folder with HELLBEND.EXE: " found; fi
  [ -n "$found" ] && is_hb "$found" || fail "no Hellbender there: ./setup.sh --game-dir DIR (the folder with HELLBEND.EXE and system/GAME.POD; a small install leaves GAME.POD on the CD: copy the CD's system/GAME.POD in)"
  found=$(cd "$found" && pwd -P)
  if ! [ game -ef "$found" ]; then
    [ ! -e game ] || [ -L game ] || fail "game is a real folder; leave it in place or move it yourself before relinking"
    ln -sfnT "$found" game
  fi
fi
say "  game -> $(readlink game || echo game)"

step "Cataloging HELLBEND.EXE (about a minute)"
catalog_args=()
lift_args=(--if-needed)
if [ "$FORCE" = 1 ]; then catalog_args=(--force); lift_args=(); fi
python3 tools/catalog.py "${catalog_args[@]}"

step "Lifting (about a minute)"
python3 run_lift.py "${lift_args[@]}" | tail -3

step "Building (several minutes)"
sh ./build-linux.sh

cat > Hellbender.sh <<EOF
#!/bin/sh
cd "$ROOT" && exec build-linux/hellbender --run "\$@"
EOF
chmod +x Hellbender.sh
printf '\n\033[32mDone: ./Hellbender.sh\033[0m\n'
