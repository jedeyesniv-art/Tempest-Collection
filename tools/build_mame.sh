#!/bin/sh
# Builds the MAME libretro core (third_party/mame-libretro, libretro/mame) with only the Tempest driver
# (src/mame/atari/tempest.cpp) -> third_party/mame-libretro/tempest_libretro.dll (Windows) or .dylib (macOS).
# Windows: run from Git Bash: MAME's makefiles want a POSIX shell + coreutils (Git's), and the compiler is the
# MinGW-w64 gcc that ships with the portable Strawberry Perl in third_party/strawberry (GNU make 4.4 too).
# macOS (MACOS.md): Xcode's command line tools (clang, make) and python3. The clone is made here when it is missing:
# libretro/mame at the commit below, shallow, with our patches (third_party/patches/mame-libretro) applied.
# Extra args go to make (e.g. -j8, REGENIE=1).
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"   # (CDPATH off: cd would print the path)
MAME="$ROOT/third_party/mame-libretro"
MAME_COMMIT=5f5a07748ce5c239c4118463ce8e6473743d4859   # MAME 0.289 (NOTES.md)

if [ "$(uname -s)" = Darwin ]; then
  if [ ! -d "$MAME/.git" ]; then
    git init -q "$MAME"
    git -C "$MAME" remote add origin https://github.com/libretro/mame.git
    git -C "$MAME" fetch -q --depth 1 origin "$MAME_COMMIT"
    git -C "$MAME" checkout -q -b llamasoft-mame FETCH_HEAD
    git -C "$MAME" -c user.name=build -c user.email=build@localhost am -q "$ROOT"/third_party/patches/mame-libretro/*.patch
  fi
  cd "$MAME"
  # (Makefile.libretro builds arm64 only as a "cross" build: Apple Silicon Macs, macOS 11 or later)
  make -f Makefile.libretro platform=osx CROSS_COMPILE=1 LIBRETRO_APPLE_PLATFORM=arm64-apple-macos11 \
    LIBRETRO_APPLE_ISYSROOT="$(xcrun --show-sdk-path)" SUBTARGET=tempest SOURCES=src/mame/atari/tempest.cpp \
    PYTHON_EXECUTABLE=python3 NOWERROR=1 -j"$(sysctl -n hw.ncpu)" "$@"
  exit
fi

MINGW="$ROOT/third_party/strawberry/c"
export PATH="$MINGW/bin:$PATH"
export MSYSTEM=MINGW64
cd "$MAME"
# The libretro OSD's Windows key table wants SDL headers (its CI has MSYS2's SDL2): our SDL3 headers do, through
# SDLMAME_SDL3 (only the scancode names are used; nothing links SDL).
mingw32-make -f Makefile.libretro platform=win MINGW64="$MINGW" CC=gcc CXX=g++ AR=ar \
  ARCHOPTS="-DSDLMAME_SDL3 -I$ROOT/third_party/SDL/include" \
  SUBTARGET=tempest SOURCES=src/mame/atari/tempest.cpp PYTHON_EXECUTABLE=python NOWERROR=1 \
  -j"$(nproc)" "$@"
