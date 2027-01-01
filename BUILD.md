# Build and run on Linux

The Linux build produces the same Windows x64 game as the official Windows builder (the port is
Win32-only by design), using a Linux-hosted LLVM-MinGW cross toolchain, and runs it through Proton
or Wine.

## Requirements

- Linux x64. Tested on Linux Mint 22.3 / Ubuntu 24.04 with an NVIDIA GTX 1080.
- A **decrypted** European **New Super Mario Bros. 2** image, product code `CTR-P-ABEP`, original
  revision (`.3ds`, `.cci` or `.cxi`). Encrypted retail images need the slot 0x2C KeyX; see the
  upstream `source/BUILD.md`.
- `python3` 3.10 or newer with `Pillow` and `pypng` (`pip install pillow pypng`, a virtualenv is
  fine).
- `cmake` 3.24 or newer, `ninja`, `curl`, `unzip`, `tar` and `xz`.
- About 7 GB free disk, and internet access for the first build (≈250 MB of pinned dependencies).
- Proton (through Steam, or in `~/.local/share/Steam/compatibilitytools.d/`) or Wine, to play.
- Vulkan drivers for the GPU; the game renders with Vulkan by default (`gpu_renderer=0` in the
  settings switches to the software renderer with Direct3D 11).

## One command

```bash
./build.sh --rom "/path/New Super Mario Bros. 2 (Europe).3ds"
```

This prepares everything and leaves the playable folder in `work/dist`:

```
work/dist/NewSuperMarioBros2.exe   the game
work/dist/SDL3.dll                 SDL 3.4.0
work/dist/NSMB2-EUR.cxi            your cartridge, extracted (from your own image)
work/dist/mii.romfs                Mii parts, generated locally
work/dist/shared-font.bcfnt        shared font, generated locally
work/dist/userdata/                save data and settings.ini
```

`./play.sh -rom "…"` builds if needed and then starts the game through Proton (or Wine).

## Options

| Option | Meaning |
| --- | --- |
| `--rom FILE` | your decrypted European cartridge image (required on the first build) |
| `--work DIR` | build tree (default `./work`; `play.sh` uses the same variable) |
| `--jobs N` | parallel compiler jobs (default: all cores) |
| `--fast` | compile the recompiled game code with `-O0` (quick toolchain check, slow game) |
| `--source DIR` | use an extracted upstream release instead of the bundled `source/` |
| `--install-to DIR` | copy the finished files into an existing game folder |

The cartridge can also be dropped in `roms/`, named in `rom.txt`, or set as `NSMB2_ROM`.

## Stages

`build.sh` prints its eight stages:

1. **Sources and dependencies** — the bundled `source/` snapshot is copied to `work/source`;
   `scripts/fetch-deps.sh` downloads and SHA-256 checks Clockwork (pinned commit), Xbyak, SDL3 3.4.0
   (mingw package), the Linux DXC release, memmap2/libc and citra_system_archives, plus
   llvm-mingw 20260616 and Rust 1.100.0.
2. **Unpack** — toolchain and sources; the two paths the project pins for the Windows build are
   shimmed: `build/upstream/SDL3-3.4.0/cmake/SDL3Config.cmake` (to the mingw package) and
   `build/upstream/dxc-1.8.2505.1/bin/x64/dxc.exe` (to the Linux dxc).
3. **Host Rust** — `rustc`/`rust-std` 1.100.0 for x86_64 Linux, installed into `work/toolchain`.
4. **Host tools** — `recomp` (ARM → C recompiler) and `ctrx` (cartridge unpacker) built from the
   project's Rust sources, as Linux binaries. `memmap2` needs `libc` on unix, so all three crates
   are built with `rustc` directly, like `scripts/build_tools.cmd` does on Windows.
5. **Cartridge** — `tools/cartridge.py --extract`, then `tools/verify_extraction.py` (ExeFS and all
   RomFS IVFC hashes), then `ctrx --code-only`. `code.bin` must hash to the supported European
   revision (`596068ed…`), otherwise the build stops.
6. **Recompilation** — `recomp emit`: the game's ARM/Thumb code becomes ~31,400 C functions
   (≈170 MB) in `work/source/generated/nsmb2-eur`.
7. **System resources** — `mii.romfs` and `shared-font.bcfnt` from the pinned
   citra_system_archives scripts (needs Pillow; `mii.py` must run from `shared_font/`, which the
   script does).
8. **Cross build and package** — CMake + Ninja with `cmake/llvm-mingw-toolchain.cmake`, the game
   code at `-O1` (`-ffp-contract=off -fwrapv`, the project's Release settings), then the files
   above are copied to `work/dist`.

## Tests

The project ships self-tests that run on the built program:

```bash
cd work/dist
wine NewSuperMarioBros2.exe --verify-textures            # ETC1A4 texture decode
wine NewSuperMarioBros2.exe --verify-display-colors      # RGB565 display transfer
wine NewSuperMarioBros2.exe --verify-startup NSMB2-EUR.cxi      # recompiled startup routine
wine NewSuperMarioBros2.exe --verify-sort-callback NSMB2-EUR.cxi # recompiled sort comparator
```

All four pass with the toolchain this repository pins.

## AppImage

```bash
./make_appimage.sh                       # after ./build.sh
./work/appimage/NewSuperMarioBros2-x86_64.AppImage
```

The script packs the game, `SDL3.dll`, `mii.romfs`, `shared-font.bcfnt` and the licences into
`work/appimage/AppDir`, then runs `appimagetool` (downloaded once to `work/AppImageKit` with a
pinned SHA-256, or uses one on your `PATH`). It never copies `NSMB2-EUR.cxi` or `userdata/`, and
stops if a ROM or save folder is found in the staging folder.

On first launch the game shows a popup asking for your decrypted European ROM (`NSMB2-EUR.cxi`,
`.3ds`, `.cci` or `.cxi`); the path is saved under the AppImage's data folder
(`~/.local/share/nsmb2-recompiled`, or `NSMB2_DATA_DIR`), together with saves, settings and the
Wine prefix. The AppImage runs the Windows game through Wine if one is found (system `wine`
or `wine64`, or a bundled `usr/bin/wine` inside the AppDir). If not, it falls back to Proton
(`PROTONPATH`, `~/.local/share/Steam/compatibilitytools.d/*/proton`, or `proton` on `PATH`) and
keeps its data in `proton-data` in the same folder. If neither is installed it shows an error.

## Rebuilding and cleaning

```bash
rm -rf work/dist && ./build.sh --rom "…"     # rebuild the game, keep the toolchain
rm -rf work                                  # full clean build
```

Deleting only `work/source` re-fetches the sources; `work/toolchain` keeps the compiler and Rust.

## Troubleshooting

- **`ModuleNotFoundError: common`** — `mii.py` resolves `../common` from the current directory; run
  the build through `build.sh`, which runs it from `shared_font/` like the Windows script does.
- **`Pass -DNSMB2_LLVM_MINGW=…`** — the toolchain file is read again by CMake's compiler check. Use
  `build.sh`, or export `NSMB2_LLVM_MINGW=/path/to/llvm-mingw`.
- **A window opens off-screen** — Proton remembers a position per prefix; move it once with the
  window manager (or delete `work/proton-data`).
- **`vulkan device lost`** — set `gpu_renderer=0` in `work/dist/userdata/settings.ini` for the
  software renderer.
- **Slow game after `--fast`** — that mode is for checking the toolchain only; rebuild without it.

## Note on the source snapshot

The `source/` folder here is the snapshot shipped inside the official release archive. The project's
git repository is older (its `CMakeLists.txt` accepts MSVC only and it lacks `src/rom_launcher.cpp`),
so the Linux build needs this snapshot. It is MIT-licensed and kept unmodified; upstream's own
`source/BUILD.md` and `source/README.md` describe the Windows workflow.
