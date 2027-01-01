#!/usr/bin/env bash
# Build New Super Mario Bros. 2 Recompiled for Windows x64 on Linux (cross build, runs under
# Wine/Proton). Uses your own legally obtained, decrypted European cartridge image.
#
# This script is the Linux equivalent of the project's scripts/build_game.ps1: it prepares the
# pinned dependencies, builds the project's Rust host tools for Linux, extracts the cartridge,
# recompiles the ARM code to C, generates the system resources and cross-compiles the game with
# llvm-mingw. No game code or game data is shipped with this repository.
#
#   ./build.sh --rom "/path/New Super Mario Bros. 2 (Europe).3ds" [options]
#
# Options
#   --rom FILE       your decrypted European cartridge image (needed on the first build)
#   --game FILE      the same, under the name launchers pass it by (Recomp Standards)
#   --keys FILE      slot 0x2C KeyX (32 hex digits), for an encrypted retail image
#   --source DIR     extracted 'source' folder of the upstream release (required on the first run;
#                    the tree is copied into WORK/source and never modified afterwards)
#   --work DIR       scratch/build tree (default: ./work)
#   --jobs N         parallel compiler jobs (default: all cores)
#   --fast           compile the game code with -O0 (quick toolchain check, slow game)
#   --prepare        RecompLauncher setup step: no headers, "progress <0..1> <text>" lines
#   --install-to DIR copy the finished game files into an existing game folder
#   -h, --help       this text
set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROM=""; SOURCE=""; WORK="$HERE/work"; JOBS=$(nproc 2>/dev/null || echo 4); FAST=0; INSTALL_TO=""; PREPARE=0; KEYS=""
# The help is the comment block at the top of this file (everything from line 2 up to the first
# line that isn't a comment).
usage() { awk 'NR > 1 { if ($0 !~ /^#/) exit; sub(/^# ?/, ""); print }' "${BASH_SOURCE[0]}"; }

while (($#)); do
  case $1 in
    -rom|--rom|--game) ROM=${2:?}; shift 2;;   # --game: the standard name launchers pass
    --keys)       KEYS=${2:?}; shift 2;;
    --rom=*)      ROM=${1#*=}; shift;;
    --source)     SOURCE=${2:?}; shift 2;;
    --work)       WORK=${2:?}; shift 2;;
    --jobs)       JOBS=${2:?}; shift 2;;
    --fast)       FAST=1; shift;;
    --prepare)    PREPARE=1; shift;;
    --install-to) INSTALL_TO=${2:?}; shift 2;;
    -h|--help)    usage; exit 0;;
    *) echo "unknown option: $1" >&2; usage >&2; exit 2;;
  esac
done
[[ -n $ROM ]] || { usage >&2; exit 2; }
[[ -f $ROM ]] || { echo "ROM not found: $ROM" >&2; exit 1; }

SRC="$WORK/source"
TC="$WORK/toolchain"
UP="$SRC/build/upstream"
BUILD="$SRC/build/linux-build"
DIST="$WORK/dist"
FAST_FLAG=$([[ $FAST == 1 ]] && echo ON || echo OFF)
CODE_SHA=596068edc3508aa8822cc389461b585d530875b02a66070fc0af25fe88e98c94

# With --prepare (RecompLauncher's setup step, run without a window and never asked anything) every
# stage prints a "progress <0..1> <text>" line the launcher shows under the step, instead of headers.
stage() { # fraction text
  if [[ ${PREPARE:-0} == 1 ]]; then
    printf 'progress %s %s\n' "$1" "$2"
  else
    printf '\n\033[1m== %s ==\033[0m\n' "$2"
  fi
}
for t in curl tar unzip python3 cmake ninja sha256sum; do
  command -v "$t" >/dev/null || { echo "missing required tool: $t" >&2; exit 1; }
done
python3 -c 'import PIL' 2>/dev/null || { echo "missing Python package: Pillow (pip install pillow)" >&2; exit 1; }
python3 -c 'import png' 2>/dev/null || { echo "missing Python package: pypng (pip install pypng)" >&2; exit 1; }
cmake_ver=$(cmake --version | head -1 | awk '{print $3}')
cmake_maj=$(echo "$cmake_ver" | cut -d. -f1)
cmake_min=$(echo "$cmake_ver" | cut -d. -f2)
if [[ -z "$cmake_maj" || -z "$cmake_min" ]] || { [[ "$cmake_maj" -eq 3 && "$cmake_min" -lt 24 ]] || [[ "$cmake_maj" -lt 3 ]]; }; then
  echo "CMake 3.24 or newer is required (found $cmake_ver)" >&2
  exit 1
fi

stage 0.02 "1/8 sources and pinned dependencies"
# The project source comes from the official release archive: its "source" folder is a newer
# snapshot than the git repository (only that one accepts the LLVM-MinGW toolchain).
UPSTREAM_TAG=v1.1.4
UPSTREAM_ASSET=New-Super-Mario-Bros-2-Windows-x64-v1.1.4.rar
UPSTREAM_SHA=383e1f344a9b716fb099de77fb9d8ddba7b816263eba07f4820a867815e869bb

extract_archive() { # archive destination
  if command -v unrar >/dev/null; then unrar x -o+ -idq "$1" "$2/"
  elif command -v 7z >/dev/null; then 7z x -y -o"$2" "$1" >/dev/null
  elif command -v 7zz >/dev/null; then 7zz x -y -o"$2" "$1" >/dev/null
  elif command -v bsdtar >/dev/null && bsdtar -tf "$1" >/dev/null 2>&1; then bsdtar -xf "$1" -C "$2"
  else return 1; fi
}

if [[ ! -e $SRC/CMakeLists.txt ]]; then
  mkdir -p "$WORK"
  if [[ -e $HERE/source/CMakeLists.txt ]]; then
    # The upstream source snapshot shipped with this repository (MIT): nothing to download.
    cp -a "$HERE/source" "$SRC"
  elif [[ -n $SOURCE ]]; then
    # An extracted release keeps the project in "source/"; accept the folder itself too.
    if [[ -e $SOURCE/source/CMakeLists.txt ]]; then cp -a "$SOURCE/source" "$SRC"
    elif [[ -e $SOURCE/CMakeLists.txt ]]; then cp -a "$SOURCE" "$SRC"
    else echo "--source does not look like the project source: $SOURCE" >&2; exit 2; fi
  else
    echo "Fetching the official release source ($UPSTREAM_TAG)"
    rar="$WORK/$UPSTREAM_ASSET"
    if [[ ! -f $rar ]] || [[ $(sha256sum "$rar" | cut -d' ' -f1) != "$UPSTREAM_SHA" ]]; then
      curl -fL --retry 3 -sS -o "$rar" \
        "https://github.com/Okxmir/new-super-mario-bros-2-recompiled/releases/download/$UPSTREAM_TAG/$UPSTREAM_ASSET"
      [[ $(sha256sum "$rar" | cut -d' ' -f1) == "$UPSTREAM_SHA" ]] || {
        echo "release archive checksum mismatch" >&2; exit 1; }
    fi
    rm -rf "$WORK/release-unpack"; mkdir -p "$WORK/release-unpack"
    if ! extract_archive "$rar" "$WORK/release-unpack"; then
      echo "Need 'unrar' or 'p7zip' (7z) to unpack the official release archive." >&2
      echo "Install one (e.g. 'sudo apt install unrar' or 'sudo apt install p7zip-full') and rerun." >&2
      exit 1
    fi
    src_dir=$(find "$WORK/release-unpack" -maxdepth 3 -type d -name source | head -1)
    [[ -n $src_dir && -e $src_dir/CMakeLists.txt ]] || {
      echo "could not find source/ in the release archive" >&2; exit 1; }
    cp -a "$src_dir" "$SRC"
  fi
fi
# Refresh the project files in WORK from this repository's source/. The block above
# creates WORK/source only once, so later edits in source/ would otherwise never reach
# the compiler. build/, extracted/, generated/ and logs/ in WORK are kept.
if [[ -e $HERE/source/CMakeLists.txt && -e $SRC/CMakeLists.txt ]]; then
  ( cd "$HERE/source" && tar -cf - --exclude=./build --exclude=./extracted --exclude=./generated --exclude=./logs . ) \
    | tar -xf - -C "$SRC"
fi
mkdir -p "$UP" "$TC" "$SRC/extracted" "$SRC/build/tools" "$SRC/logs"
bash "$HERE/scripts/fetch-deps.sh" "$UP" "$TC"

stage 0.08 "2/8 unpack toolchain and upstream sources"
mkdir -p "$TC/llvm-mingw"
[[ -e $TC/llvm-mingw/bin/x86_64-w64-mingw32-clang ]] || \
  tar -xJf "$TC/llvm-mingw.tar.xz" -C "$TC/llvm-mingw" --strip-components=1
if [[ ! -d $UP/clockwork-master ]]; then
  unzip -q -o "$UP/clockwork-pinned.zip" -d "$UP"
  mv "$UP"/clockwork-[0-9a-f]* "$UP/clockwork-master" 2>/dev/null || true
fi
[[ -e $UP/xbyak-df112862583c2d327c1d9782fd28f53aa675f11d/xbyak/xbyak.h ]] || unzip -q -o "$UP/xbyak-pinned.zip" -d "$UP"
[[ -e $UP/memmap2-0.9.11/src/lib.rs ]] || tar -xzf "$UP/memmap2-0.9.11.crate" -C "$UP"
[[ -e $UP/libc-0.2.191/src/lib.rs ]] || tar -xzf "$UP/libc-0.2.191.crate" -C "$UP"
[[ -d $UP/citra_system_archives-f470e0c9d341db73b8a24880295d2eab4cd81660 ]] || unzip -q -o "$UP/system-archives-pinned.zip" -d "$UP"
[[ -e $UP/SDL3-3.4.0/x86_64-w64-mingw32/lib/cmake/SDL3/SDL3Config.cmake ]] || unzip -q -o "$UP/SDL3-devel-3.4.0-mingw.zip" -d "$UP"
[[ -e $UP/dxc-1.8.2505.1/bin/dxc ]] || { mkdir -p "$UP/dxc-1.8.2505.1"; tar -xzf "$UP/linux_dxc_2025_07_14.x86_64.tar.gz" -C "$UP/dxc-1.8.2505.1"; }
# CMakeLists.txt hardcodes <upstream>/dxc-1.8.2505.1/bin/x64/dxc.exe (the Windows release): give it
# the Linux dxc of the same release instead.
mkdir -p "$UP/dxc-1.8.2505.1/bin/x64"
cat > "$UP/dxc-1.8.2505.1/bin/x64/dxc.exe" <<EOF
#!/bin/sh
DIR=$UP/dxc-1.8.2505.1
LD_LIBRARY_PATH="\$DIR/lib\${LD_LIBRARY_PATH:+:\$LD_LIBRARY_PATH}" exec "\$DIR/bin/dxc" "\$@"
EOF
chmod +x "$UP/dxc-1.8.2505.1/bin/x64/dxc.exe"
# CMakeLists.txt also pins SDL3_DIR to the Visual Studio package layout; forward to the mingw one.
mkdir -p "$UP/SDL3-3.4.0/cmake"
cat > "$UP/SDL3-3.4.0/cmake/SDL3Config.cmake" <<'EOF'
include("${CMAKE_CURRENT_LIST_DIR}/../x86_64-w64-mingw32/lib/cmake/SDL3/SDL3Config.cmake")
EOF

stage 0.14 "3/8 host Rust 1.100.0"
RUSTC="$TC/rustenv/bin/rustc"
if [[ ! -x $RUSTC ]]; then
  rm -rf "$TC/rsrc"; mkdir -p "$TC/rsrc/rustc" "$TC/rsrc/std"
  tar -xJf "$TC/rustc-1.100.0-x86_64-unknown-linux-gnu.tar.xz" -C "$TC/rsrc/rustc" --strip-components=1
  tar -xJf "$TC/rust-std-1.100.0-x86_64-unknown-linux-gnu.tar.xz" -C "$TC/rsrc/std" --strip-components=1
  "$TC/rsrc/rustc/install.sh" --prefix="$TC/rustenv" --disable-ldconfig --without=rust-docs >/dev/null
  "$TC/rsrc/std/install.sh"   --prefix="$TC/rustenv" --disable-ldconfig --without=rust-docs >/dev/null
fi
echo "  $("$RUSTC" --version)"

stage 0.22 "4/8 host tools: recomp and ctrx (scripts/build_tools.cmd, for Linux)"
[[ -x $SRC/build/tools/recomp ]] || {
  python3 "$SRC/tools/prepare_recompiler.py" "$UP/clockwork-master/tools/recomp/src" "$SRC/build/tools/recomp-src"
  "$RUSTC" --edition=2024 -C opt-level=2 -C debuginfo=0 --crate-name recomp \
    "$SRC/build/tools/recomp-src/main.rs" -o "$SRC/build/tools/recomp"
}
[[ -x $SRC/build/tools/ctrx ]] || {
  # memmap2 uses libc on unix, which the Windows gnullvm path never needs.
  "$RUSTC" --edition=2021 -C opt-level=2 --crate-type rlib --crate-name libc \
    --cfg 'feature="std"' --cfg 'feature="default"' --cfg 'feature="extra_traits"' \
    "$UP/libc-0.2.191/src/lib.rs" -o "$SRC/build/tools/liblibc.rlib"
  "$RUSTC" --edition=2021 -C opt-level=2 --crate-type rlib --crate-name memmap2 \
    --extern libc="$SRC/build/tools/liblibc.rlib" \
    "$UP/memmap2-0.9.11/src/lib.rs" -o "$SRC/build/tools/libmemmap2.rlib"
  "$RUSTC" --edition=2024 -C opt-level=2 -C debuginfo=0 --crate-name ctrx \
    -L "$SRC/build/tools" --extern memmap2="$SRC/build/tools/libmemmap2.rlib" \
    --extern libc="$SRC/build/tools/liblibc.rlib" \
    "$UP/clockwork-master/tools/ctrx/src/main.rs" -o "$SRC/build/tools/ctrx"
}

stage 0.32 "5/8 cartridge (scripts/prepare.ps1, extracting part)"
if [[ ! -e $SRC/extracted/NSMB2-EUR.cxi ]]; then
  key_args=()
  [[ -n $KEYS ]] && key_args=(--key-file "$KEYS")
  python3 "$SRC/tools/cartridge.py" --extract "$SRC/extracted/NSMB2-EUR.pending.cxi" "$ROM" ${key_args[@]+"${key_args[@]}"}
  python3 "$SRC/tools/verify_extraction.py" "$SRC/extracted/NSMB2-EUR.pending.cxi"
  mv "$SRC/extracted/NSMB2-EUR.pending.cxi" "$SRC/extracted/NSMB2-EUR.cxi"
fi
if [[ ! -e $SRC/extracted/nsmb2-eur/code.bin ]]; then
  "$SRC/build/tools/ctrx" --code-only "$SRC/extracted/NSMB2-EUR.cxi" "$SRC/extracted/nsmb2-eur" \
    | tee "$SRC/logs/extraction.txt"
fi
got=$(sha256sum "$SRC/extracted/nsmb2-eur/code.bin" | cut -d' ' -f1)
[[ $got == "$CODE_SHA" ]] || {
  echo "This cartridge is not the supported European original revision (code.bin $got)." >&2; exit 1; }
echo "  code.bin matches CTR-P-ABEP (original revision)"

stage 0.45 "6/8 ARM -> C recompilation"
if [[ ! -e $SRC/generated/nsmb2-eur/recomp_0010.c ]]; then
  mkdir -p "$SRC/build/generated-staging" "$SRC/generated/nsmb2-eur"
  "$SRC/build/tools/recomp" emit "$SRC/extracted/nsmb2-eur" "$SRC/build/generated-staging" \
    | tee "$SRC/logs/recompile.txt"
  cp -f "$SRC/build/generated-staging"/* "$SRC/generated/nsmb2-eur/"
fi
echo "  $(ls "$SRC/generated/nsmb2-eur"/*.c | wc -l) C files, $(du -sh "$SRC/generated/nsmb2-eur" | cut -f1)"

stage 0.62 "7/8 system resources (scripts/prepare_system.ps1)"
SYSA="$UP/citra_system_archives-f470e0c9d341db73b8a24880295d2eab4cd81660"
# mii.py appends "../" to sys.path, so it must run from shared_font (as prepare_system.ps1 does).
[[ -e $SRC/extracted/mii.romfs ]] || (
  cd "$SYSA/shared_font" && python3 "$SYSA/mii/mii.py" -c "$SYSA/mii/custom" "$SRC/extracted/mii.romfs" )
if [[ ! -e $SRC/extracted/shared-font.bcfnt ]]; then
  ( cd "$SYSA/shared_font" && python3 create_png.py && cp -f reserved_unicode_chars/*.png . && python3 bcfnt.py -c -y -f code.bcfnt )
  cp -f "$SYSA/shared_font/code.bcfnt" "$SRC/extracted/shared-font.bcfnt"
fi

stage 0.68 "8/8 cross build and package"
export NSMB2_LLVM_MINGW="$TC/llvm-mingw"
cmake -S "$SRC" -B "$BUILD" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$HERE/cmake/llvm-mingw-toolchain.cmake" \
  -DNSMB2_LLVM_MINGW="$TC/llvm-mingw" \
  -DCMAKE_BUILD_TYPE=Release \
  -DPython3_EXECUTABLE="$(command -v python3)" \
  -DNSMB2_FAST_BUILD="$FAST_FLAG"
cmake --build "$BUILD" --parallel "$JOBS"

mkdir -p "$DIST/licenses" "$DIST/userdata"
cp -f "$BUILD/NewSuperMarioBros2.exe" "$BUILD/SDL3.dll" "$SRC/extracted/NSMB2-EUR.cxi" \
      "$SRC/extracted/mii.romfs" "$SRC/extracted/shared-font.bcfnt" "$DIST/"
cp -f "$SRC/licenses/Clockwork.txt" "$SRC/licenses/LuigisMansion2Recompiled.txt" "$SRC/licenses/Inter-OFL.txt" "$DIST/licenses/" 2>/dev/null || true
cp -f "$UP/SDL3-3.4.0/LICENSE.txt" "$DIST/licenses/SDL.txt" 2>/dev/null || true
cp -f "$UP/xbyak-df112862583c2d327c1d9782fd28f53aa675f11d/COPYRIGHT" "$DIST/licenses/Xbyak.txt" 2>/dev/null || true
[[ -e $DIST/userdata/settings.ini ]] || printf 'language=1\n' > "$DIST/userdata/settings.ini"
[[ ${PREPARE:-0} == 1 ]] && printf 'progress 1.0 Ready to play\n'
echo "  Playable folder: $DIST"

if [[ -n $INSTALL_TO ]]; then
  stage 0.98 "install into $INSTALL_TO"
  mkdir -p "$INSTALL_TO"
  cp -f "$DIST/NewSuperMarioBros2.exe" "$DIST/SDL3.dll" "$DIST/NSMB2-EUR.cxi" \
        "$DIST/mii.romfs" "$DIST/shared-font.bcfnt" "$INSTALL_TO/"
  echo "  Done. Start NewSuperMarioBros2.exe there (Wine, or Proton as a RecompLauncher game)."
fi
