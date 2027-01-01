#!/usr/bin/env bash
# Package the built game as a Linux AppImage.
#
# The AppImage contains the game, its SDL3 runtime and the locally generated
# system resources. It never contains a ROM or save data: on first launch the
# game shows a popup asking for the player's own decrypted European New Super
# Mario Bros. 2 image (.3ds, .cci or .cxi) and remembers it.
#
#   ./make_appimage.sh [--work DIR] [--output FILE]
#
# The game must be built first (./build.sh --rom <your ROM>). Playing the
# AppImage needs Wine on the PC; saves, settings and the Wine prefix live in
# ~/.local/share/nsmb2-recompiled (override with NSMB2_DATA_DIR).
set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
WORK=${NSMB2_WORK:-$HERE/work}
OUTPUT=""

usage() { awk 'NR > 1 { if ($0 !~ /^#/) exit; sub(/^# ?/, ""); print }' "${BASH_SOURCE[0]}"; }

while (($#)); do
  case $1 in
    --work)   WORK=${2:?}; shift 2;;
    --output) OUTPUT=${2:?}; shift 2;;
    -h|--help) usage; exit 0;;
    *) echo "unknown option: $1" >&2; usage >&2; exit 2;;
  esac
done

DIST="$WORK/dist"
for file in NewSuperMarioBros2.exe SDL3.dll mii.romfs shared-font.bcfnt; do
  [[ -f "$DIST/$file" ]] || {
    echo "Missing $DIST/$file." >&2
    echo "Build the game first: ./build.sh --rom \"/path/New Super Mario Bros. 2 (Europe).3ds\"" >&2
    exit 1
  }
done
[[ -f "$HERE/packaging/nsmb2.desktop" && -f "$HERE/packaging/nsmb2.png" ]] || {
  echo "Missing packaging files in $HERE/packaging" >&2
  exit 1
}

# appimagetool: use the one on PATH, else download the pinned release once.
APPTOOL="$WORK/AppImageKit/appimagetool-x86_64.AppImage"
APPTOOL_URL="https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage"
APPTOOL_SHA="e8c1169c4af66c3184d7ee110713d4be04befe671fa358e2c1591ee840553b03"
if command -v appimagetool >/dev/null 2>&1; then
  TOOL="appimagetool"
else
  if [[ ! -x "$APPTOOL" ]]; then
    echo "Downloading appimagetool..."
    mkdir -p "$(dirname "$APPTOOL")"
    curl -fL --retry 3 -sS -o "$APPTOOL.part" "$APPTOOL_URL"
    if [[ "$(sha256sum "$APPTOOL.part" | cut -d' ' -f1)" != "$APPTOOL_SHA" ]]; then
      rm -f "$APPTOOL.part"
      echo "appimagetool checksum mismatch; not using the download." >&2
      exit 1
    fi
    mv -f "$APPTOOL.part" "$APPTOOL"
    chmod +x "$APPTOOL"
  fi
  TOOL="$APPTOOL"
fi

APPDIR="$WORK/appimage/AppDir"
OUTDIR="$WORK/appimage"
[[ -n "$OUTPUT" ]] || OUTPUT="$OUTDIR/NewSuperMarioBros2-x86_64.AppImage"

rm -rf "$APPDIR"
mkdir -p "$APPDIR/licenses"
cp -f "$DIST/NewSuperMarioBros2.exe" "$DIST/SDL3.dll" "$DIST/mii.romfs" "$DIST/shared-font.bcfnt" "$APPDIR/"
cp -f "$DIST"/licenses/* "$APPDIR/licenses/" 2>/dev/null || true
cp -f "$HERE/packaging/nsmb2.png" "$APPDIR/nsmb2.png"
cp -f "$HERE/packaging/nsmb2.desktop" "$APPDIR/nsmb2.desktop"

cat > "$APPDIR/AppRun" <<'EOF'
#!/bin/sh
# AppRun for the New Super Mario Bros. 2 AppImage.
# The ROM is not bundled: on first launch the game asks for the player's own
# decrypted European cartridge image (.3ds, .cci or .cxi) and remembers it.
set -eu

HERE=$(dirname "$(readlink -f "$0")")
DATA="${NSMB2_DATA_DIR:-${XDG_DATA_HOME:-$HOME/.local/share}/nsmb2-recompiled}"
mkdir -p "$DATA"
export NSMB2_DATA_DIR="$DATA"

# Wine: a bundled copy if present, then the system Wine, then Proton.
WINE="${NSMB2_WINE:-}"
if [ -z "$WINE" ] && [ -x "$HERE/usr/bin/wine" ]; then WINE="$HERE/usr/bin/wine"; fi
if [ -z "$WINE" ] && command -v wine >/dev/null 2>&1; then WINE=wine; fi
if [ -z "$WINE" ] && command -v wine64 >/dev/null 2>&1; then WINE=wine64; fi
PROTON=""
if [ -z "$WINE" ]; then
    if [ -n "${PROTONPATH:-}" ] && [ -x "${PROTONPATH}/proton" ]; then
        PROTON="${PROTONPATH}/proton"
    fi
    if [ -z "$PROTON" ]; then
        PROTON=$(ls -d "$HOME/.local/share/Steam/compatibilitytools.d"/*/proton 2>/dev/null | sort -V | tail -1 || true)
    fi
    if [ -z "$PROTON" ] && command -v proton >/dev/null 2>&1; then PROTON=$(command -v proton); fi
fi
if [ -z "$WINE" ] && [ -z "$PROTON" ]; then
    MESSAGE="New Super Mario Bros. 2 needs Wine or Proton to run. Install Wine (for example with your package manager) or Steam with Proton, then start this AppImage again."
    if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
        if command -v zenity >/dev/null 2>&1; then
            zenity --error --title="New Super Mario Bros. 2" --text="$MESSAGE" >/dev/null 2>&1 || true
        elif command -v kdialog >/dev/null 2>&1; then
            kdialog --title "New Super Mario Bros. 2" --error "$MESSAGE" >/dev/null 2>&1 || true
        elif command -v xmessage >/dev/null 2>&1; then
            xmessage -center -title "New Super Mario Bros. 2" "$MESSAGE" >/dev/null 2>&1 || true
        elif command -v notify-send >/dev/null 2>&1; then
            notify-send "New Super Mario Bros. 2" "$MESSAGE" >/dev/null 2>&1 || true
        fi
    fi
    printf '%s\n' "$MESSAGE" >&2
    exit 1
fi

# A ROM passed on the command line may be a Unix path; Wine wants a Windows path.
if [ "$#" -gt 0 ] && [ -f "$1" ] && command -v winepath >/dev/null 2>&1; then
    CONVERTED=$(winepath -w "$1" 2>/dev/null || true)
    if [ -n "$CONVERTED" ]; then
        shift
        set -- "$CONVERTED" "$@"
    fi
fi

if [ -n "$WINE" ]; then
    # Keep the Wine prefix with the saves unless the caller already chose one.
    if [ -z "${WINEPREFIX:-}" ]; then
        WINEPREFIX="$DATA/wineprefix"
        export WINEPREFIX
    fi
    exec "$WINE" "$HERE/NewSuperMarioBros2.exe" "$@"
fi

# Proton runs the Windows game through its own Steam compatibility prefix.
if [ -z "${STEAM_COMPAT_DATA_PATH:-}" ]; then
    STEAM_COMPAT_DATA_PATH="${WINEPREFIX:-$DATA/proton-data}"
    export STEAM_COMPAT_DATA_PATH
fi
export STEAM_COMPAT_CLIENT_INSTALL_PATH="${STEAM_COMPAT_CLIENT_INSTALL_PATH:-$HOME/.local/share/Steam}"
export PROTON_USE_XALIA="${PROTON_USE_XALIA:-0}"
exec "$PROTON" run "$HERE/NewSuperMarioBros2.exe" "$@"
EOF
chmod +x "$APPDIR/AppRun"

# Safety net: never pack a cartridge image or player data.
if find "$APPDIR" \( -iname '*.3ds' -o -iname '*.cci' -o -iname '*.cxi' -o -name 'userdata' \) | grep -q .; then
    echo "Refusing to package a ROM or player data found in $APPDIR" >&2
    exit 1
fi

mkdir -p "$(dirname "$OUTPUT")"
echo "Building $OUTPUT"
ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "$TOOL" --no-appstream "$APPDIR" "$OUTPUT"
chmod +x "$OUTPUT"
echo "AppImage ready: $OUTPUT"
