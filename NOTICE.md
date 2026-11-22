# Notices

This repository builds **New Super Mario Bros. 2 Recompiled**, a native x64
port of the European Nintendo 3DS release (`CTR-P-ABEP`).

- The port, including the `source/` snapshot here, is
  [Okxmir/new-super-mario-bros-2-recompiled](https://github.com/Okxmir/new-super-mario-bros-2-recompiled),
  MIT License, Copyright (c) 2026 New Super Mario Bros. 2 Recompiled contributors.
- The recompilation runtime is
  [Clockwork](https://github.com/watchmakerers/clockwork), MIT License,
  Copyright (c) 2026 watchmakerers. Its notice is in `source/licenses/`.
- [Luigi's Mansion 2 Recompiled](https://github.com/Okxmir) contributed code
  used by the port; its notice is in `source/licenses/LuigisMansion2Recompiled.txt`.
- The Linux build scripts here (`build.sh`, `play.sh`, `scripts/fetch-deps.sh`,
  `cmake/llvm-mingw-toolchain.cmake`) mirror the project's PowerShell stages and
  are MIT, Copyright (c) 2026 HassanB48 and contributors.
- Build-time dependencies keep their own licences and are downloaded, not
  redistributed: LLVM-MinGW (Apache-2.0 with LLVM exceptions), SDL 3 (zlib),
  Xbyak (BSD-3-Clause), DirectXShaderCompiler (Apache-2.0 with LLVM
  exceptions), Rust (MIT/Apache-2.0), citra_system_archives (GPLv2+).

No game code and no game data are included. The game is recompiled on the
user's machine from their own legally obtained cartridge.
