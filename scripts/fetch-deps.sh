#!/usr/bin/env bash
# Fetch the pinned dependencies of the New Super Mario Bros. 2 recomp for a Linux-hosted build.
# Versions and SHA-256 hashes are the ones the project pins in scripts/prepare.ps1 and
# scripts/portable_tools.ps1, so the Linux build uses exactly the same sources as the Windows one.
#
#   scripts/fetch-deps.sh <upstream-dir> <toolchain-dir>
set -uo pipefail
UP=${1:?usage: fetch-deps.sh <upstream-dir> <toolchain-dir>}
TC=${2:?usage: fetch-deps.sh <upstream-dir> <toolchain-dir>}
mkdir -p "$UP" "$TC" || exit 1
cd "$UP" || exit 1

gh_digest() { # owner/repo tag asset-name -> sha256
  curl -s "https://api.github.com/repos/$1/releases/tags/$2" |
    python3 -c "import json,sys
r=json.load(sys.stdin)
for a in r.get('assets',[]):
    if a['name']=='$3':
        d=a.get('digest') or ''
        print(d.split(':',1)[1] if ':' in d else '')
        break"
}

fetch() { # url outfile [sha256]
  local url=$1 out=$2 want=${3:-}
  if [ -f "$out" ] && { [ -z "$want" ] || [ "$(sha256sum "$out" | cut -d' ' -f1)" = "$want" ]; }; then
    echo "OK   (cached) $out"; return 0
  fi
  echo "GET  $out"
  curl -fL --retry 3 --connect-timeout 30 -sS -o "$out.partial" "$url" ||
    { echo "FAIL download $url" >&2; return 1; }
  if [ -n "$want" ]; then
    local got; got=$(sha256sum "$out.partial" | cut -d' ' -f1)
    if [ "$got" != "$want" ]; then
      echo "FAIL sha256 $out: got $got want $want" >&2; rm -f "$out.partial"; return 1
    fi
  fi
  mv "$out.partial" "$out"; echo "OK   $(sha256sum "$out" | cut -d' ' -f1)  $out"
}

# Recompiler runtime and tool sources (the commit scripts/prepare.ps1 pins).
fetch "https://codeload.github.com/watchmakerers/clockwork/zip/3047d9e990be4ac2c84174cb570dfec569c882e9" \
      clockwork-pinned.zip 7923e82994e3a06f7aa17dfdb2a6e25a608e3495227baf1a0fdbcc32dfbe1ded
fetch "https://codeload.github.com/herumi/xbyak/zip/df112862583c2d327c1d9782fd28f53aa675f11d" \
      xbyak-pinned.zip b0e8d74a5813d4c4d2baa550b889b7f7c2696e471dfb8de1554ce47f7e52d7f8

SDL_SHA=$(gh_digest libsdl-org/SDL release-3.4.0 SDL3-devel-3.4.0-mingw.zip)
fetch "https://github.com/libsdl-org/SDL/releases/download/release-3.4.0/SDL3-devel-3.4.0-mingw.zip" \
      SDL3-devel-3.4.0-mingw.zip "$SDL_SHA"

DXC_SHA=$(gh_digest microsoft/DirectXShaderCompiler v1.8.2505.1 linux_dxc_2025_07_14.x86_64.tar.gz)
fetch "https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.8.2505.1/linux_dxc_2025_07_14.x86_64.tar.gz" \
      linux_dxc_2025_07_14.x86_64.tar.gz "$DXC_SHA"

fetch "https://static.crates.io/crates/memmap2/memmap2-0.9.11.crate" memmap2-0.9.11.crate \
      d1219ed1b7f229ee7104d281dd01d6802fe28bb6e95d292942c4daacdeb798c0
# memmap2 needs libc on unix; the Windows build never does.
fetch "https://static.crates.io/crates/libc/libc-0.2.191.crate" libc-0.2.191.crate ""

# Mii resources and the shared font (scripts/prepare_system.ps1).
fetch "https://codeload.github.com/B3n30/citra_system_archives/zip/f470e0c9d341db73b8a24880295d2eab4cd81660" \
      system-archives-pinned.zip 2f2072de4026462e786bc0e6040238a6fde356325041cabc4d66f9432f75e3db

# Same llvm-mingw release the Windows portable builder pins, built for a Linux host.
LM_SHA=$(gh_digest mstorsjo/llvm-mingw 20260616 llvm-mingw-20260616-ucrt-ubuntu-22.04-x86_64.tar.xz)
fetch "https://github.com/mstorsjo/llvm-mingw/releases/download/20260616/llvm-mingw-20260616-ucrt-ubuntu-22.04-x86_64.tar.xz" \
      "$TC/llvm-mingw.tar.xz" "$LM_SHA"

# Host Rust, same version as the portable builder's (1.100.0), for x86_64 Linux.
for comp in rustc rust-std; do
  name="$comp-1.100.0-x86_64-unknown-linux-gnu"
  want=$(curl -fsSL "https://static.rust-lang.org/dist/$name.tar.xz.sha256" | cut -d' ' -f1)
  fetch "https://static.rust-lang.org/dist/$name.tar.xz" "$TC/$name.tar.xz" "$want"
done
echo "=== dependencies ready ==="
