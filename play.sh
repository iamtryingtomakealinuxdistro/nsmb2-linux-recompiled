#!/usr/bin/env bash
# RecompLauncher start script for New Super Mario Bros. 2 Recompiled (Linux).
# Builds the game from your own decrypted European cartridge the first time, then starts it.
#
#   ./play.sh -rom "/path/New Super Mario Bros. 2 (Europe).3ds"
#
# RecompLauncher passes the cartridge you pick on its game page as: -rom <file>
set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
WORK=${NSMB2_WORK:-$HERE/work}
ROM=""; BUILD_ARGS=()

while (($#)); do
  case $1 in
    -rom|--rom)   ROM=${2:?}; shift 2;;
    --rom=*)      ROM=${1#*=}; shift;;
    --work)       WORK=${2:?}; shift 2;;
    --jobs)       BUILD_ARGS+=("--jobs" "$2"); shift 2;;
    --fast)       BUILD_ARGS+=("--fast"); shift;;
    --rebuild)    rm -rf "$WORK/dist"; shift;;
    -h|--help)    sed -n '2,8p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0;;
    *) echo "unknown option: $1" >&2; exit 2;;
  esac
done

# The cartridge: the flag, else $NSMB2_ROM, else rom.txt, else a dump in the folder or roms/.
if [[ -z $ROM ]]; then
  [[ -n ${NSMB2_ROM:-} ]] && ROM=$NSMB2_ROM
fi
if [[ -z $ROM && -f $HERE/rom.txt ]]; then
  candidate=$(head -1 "$HERE/rom.txt" | tr -d '\r')
  [[ -f $candidate ]] && ROM=$candidate
fi
if [[ -z $ROM ]]; then
  for dir in "$HERE/roms" "$HERE"; do
    for f in "$dir"/*.3ds "$dir"/*.cci "$dir"/*.cxi; do
      [[ -f $f ]] && { ROM=$f; break 2; }
    done
  done
fi
if [[ -z $ROM || ! -f $ROM ]]; then
  cat >&2 <<'MSG'
No cartridge given.

Choose your decrypted European New Super Mario Bros. 2 image (.3ds, CTR-P-ABEP) on the
game's page in RecompLauncher, or pass it here:

    ./play.sh -rom "/path/New Super Mario Bros. 2 (Europe).3ds"

A .3ds file can also be dropped in a "roms" folder next to this script.
MSG
  exit 2
fi

GAME=$WORK/dist/NewSuperMarioBros2.exe
if [[ ! -e $GAME ]]; then
  echo "First run: building New Super Mario Bros. 2 from your cartridge."
  echo "This happens once and takes several minutes (it downloads the pinned compiler and"
  echo "translates the game's code). Progress below."
  "$HERE/build.sh" --rom "$ROM" --work "$WORK" ${BUILD_ARGS[@]+"${BUILD_ARGS[@]}"}
fi
[[ -e $GAME ]] || { echo "build did not produce $GAME" >&2; exit 1; }

# Start it: Proton first (what Windows recomps run through), Wine as the fallback.
proton_bin() {
  if [[ -n ${PROTONPATH:-} && -x $PROTONPATH/proton ]]; then echo "$PROTONPATH/proton"; return; fi
  local newest
  newest=$(ls -d "$HOME/.local/share/Steam/compatibilitytools.d"/*/proton 2>/dev/null | sort -V | tail -1 || true)
  if [[ -n $newest && -x $newest ]]; then echo "$newest"; return; fi
  command -v proton || true
}
PROTON=$(proton_bin)
if [[ -n $PROTON ]]; then
  echo "Starting through Proton: $PROTON"
  mkdir -p "$WORK/proton-data"
  STEAM_COMPAT_DATA_PATH="$WORK/proton-data" \
  STEAM_COMPAT_CLIENT_INSTALL_PATH="${STEAM_COMPAT_CLIENT_INSTALL_PATH:-$HOME/.local/share/Steam}" \
  PROTON_USE_XALIA="${PROTON_USE_XALIA:-0}" \
    exec "$PROTON" run "$GAME"
fi
if command -v wine >/dev/null; then
  echo "Proton not found; starting through Wine."
  WINEPREFIX="$WORK/wineprefix" exec wine "$GAME"
fi
echo "No Proton or Wine found: install Steam with a Proton version, or Wine, to play." >&2
exit 1
