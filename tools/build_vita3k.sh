#!/bin/sh
# macOS (MACOS.md): builds the Vita3K libretro core (third_party/vita3k-libretro, WizzardSK/vita3k-libretro) ->
# build_vita3k/lib/vita3k_libretro.dylib (~2.5 min on an M3 Max), as the fork's own macOS CI does (its ci-macos-arm64 preset: OpenSSL
# and Boost built here), with Make in place of Ninja. A missing clone is fetched at the pinned commit with our patches
# (third_party/patches/vita3k-libretro). Configure downloads FFmpeg and curl. Extra args go to cmake --build.
# Windows: tools\build_vita3k.bat.
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
SRC="$ROOT/third_party/vita3k-libretro"
OUT="$ROOT/build_vita3k"
COMMIT=29ad0e79ec933acb3e1350bdeff5f670a3feb4d8
if [ ! -d "$SRC/.git" ]; then
  mkdir -p "$SRC"
  git -C "$SRC" init -q
  git -C "$SRC" fetch -q --depth 1 https://github.com/WizzardSK/vita3k-libretro.git "$COMMIT"
  git -C "$SRC" checkout -q -b llamasoft-vita FETCH_HEAD
  git -C "$SRC" -c user.name=build -c user.email=build@localhost am -q "$ROOT"/third_party/patches/vita3k-libretro/*.patch
fi
git -C "$SRC" submodule update --init --recursive --depth 1 --jobs 8 -q
export CMAKE_POLICY_VERSION_MINIMUM=3.5
if [ ! -f "$OUT/CMakeCache.txt" ]; then
  cmake -S "$SRC" -B "$OUT" -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release -DBUILD_LIBRETRO=ON \
    -DCMAKE_OSX_ARCHITECTURES=arm64 -DFORCE_BUILD_OPENSSL_MAC=ON -DVITA3K_FORCE_CUSTOM_BOOST=ON
fi
cmake --build "$OUT" --config Release --target vita3k_libretro -j"$(sysctl -n hw.ncpu)" "$@"
find "$OUT" -name vita3k_libretro.dylib
