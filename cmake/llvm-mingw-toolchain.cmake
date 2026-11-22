# Cross-compile the NSMB2 Windows x64 build from Linux with llvm-mingw.
# Same toolchain release the project's portable Windows builder pins
# (llvm-mingw 20260616, UCRT), built for a Linux host. It satisfies the project's guard in
# CMakeLists.txt: WIN32 + 64-bit + MINGW + Clang.
#
# Pass the llvm-mingw root in NSMB2_LLVM_MINGW (build.sh does this):
#   cmake -DNSMB2_LLVM_MINGW=/path/to/llvm-mingw ...
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

# This file is also read by the compiler ABI try_compile, which does not inherit ordinary
# -D cache entries: forward it, and accept the environment as the fallback.
set(CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ${CMAKE_TRY_COMPILE_PLATFORM_VARIABLES} NSMB2_LLVM_MINGW)
if(NOT NSMB2_LLVM_MINGW AND DEFINED ENV{NSMB2_LLVM_MINGW})
    set(NSMB2_LLVM_MINGW "$ENV{NSMB2_LLVM_MINGW}")
endif()
if(NOT NSMB2_LLVM_MINGW)
    message(FATAL_ERROR "Pass -DNSMB2_LLVM_MINGW=<llvm-mingw root> (build.sh sets it for you)")
endif()

set(_nsmb2_triple x86_64-w64-mingw32)
set(CMAKE_C_COMPILER   "${NSMB2_LLVM_MINGW}/bin/${_nsmb2_triple}-clang")
set(CMAKE_CXX_COMPILER "${NSMB2_LLVM_MINGW}/bin/${_nsmb2_triple}-clang++")
set(CMAKE_RC_COMPILER  "${NSMB2_LLVM_MINGW}/bin/${_nsmb2_triple}-windres")
set(CMAKE_AR           "${NSMB2_LLVM_MINGW}/bin/llvm-ar")
set(CMAKE_RANLIB       "${NSMB2_LLVM_MINGW}/bin/llvm-ranlib")
set(CMAKE_STRIP        "${NSMB2_LLVM_MINGW}/bin/llvm-strip")
set(CMAKE_DLLTOOL      "${NSMB2_LLVM_MINGW}/bin/${_nsmb2_triple}-dlltool")

set(CMAKE_FIND_ROOT_PATH "${NSMB2_LLVM_MINGW}/${_nsmb2_triple}")
# Host programs (Python3, Ninja, CMake) come from the Linux host; headers and libraries from the
# mingw sysroot.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
