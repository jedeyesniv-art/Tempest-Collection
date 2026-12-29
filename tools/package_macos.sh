#!/bin/bash
# The Mac release (MACOS.md "The .app", issue #52): builds "Tempest Collection.app" (the launcher, native T2K, T3K,
# arcade Tempest and TxK, with the MAME / Vita3K cores and MoltenVK) and zips it with a README.
#   tools/package_macos.sh [version]      (version: default git describe; the release job passes the tag)
#   -> dist/macos/TempestCollection-<version>-macOS.zip
# Needs Xcode's command line tools, CMake, python3 and Homebrew's molten-vk (and vulkan-headers when the Vita3K core
# comes from a cache: .github/workflows/macos-release.yml). A core that is not built yet is built here (MAME ~2 min,
# Vita3K ~3 min on an M3 Max). arm64 only, macOS 13.3 or later (the Vita3K core's floor). Ad-hoc signed, not
# notarized: Gatekeeper asks once (README.txt). Ends with a check that refuses game files, firmware and saves.
set -euo pipefail
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$ROOT"
VERSION="${1:-$(git describe --tags --always)}"
MINOS=13.3
BUILD="$ROOT/build-mac-release"
OUT="$ROOT/dist/macos"
STAGE="$OUT/Tempest Collection $VERSION"
APP="$STAGE/Tempest Collection.app"
ZIP="$OUT/TempestCollection-$VERSION-macOS.zip"
MAME_CORE="$ROOT/third_party/mame-libretro/tempest_libretro.dylib"
VITA_CORE="$ROOT/build_vita3k/lib/vita3k_libretro.dylib"
MOLTENVK="$(brew --prefix molten-vk)"

# ---- the cores and the programs ----
[ -f "$MAME_CORE" ] || sh tools/build_mame.sh
[ -f "$VITA_CORE" ] || sh tools/build_vita3k.sh
cmake -S . -B "$BUILD" -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET="$MINOS" > /dev/null
cmake --build "$BUILD" -j"$(sysctl -n hw.ncpu)" --target tempest t2k_native t3k t81 txk

# ---- the bundle ----
rm -rf "$OUT"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources/licences/patches"
for p in tempest t2k_native t3k t81 txk; do cp "$BUILD/$p" "$APP/Contents/MacOS/"; done
cp "$MAME_CORE" "$VITA_CORE" "$MOLTENVK/lib/libMoltenVK.dylib" "$APP/Contents/MacOS/"
R="$APP/Contents/Resources"
cp -R art/panels "$R/art"
cp -R art/sounds "$R/sounds"
# The jukebox's TxK PC beta music (21 Ogg Vorbis files, 138 MB; src/jukebox.h): only the music of the free January
# 2015 TxK VR demo, which the Windows release ships whole. From TXKPC_DEMO (the demo's folder), else "TxK VR Demo"
# in the repo folder (as package_collection.ps1), else unpacked (7-Zip: Homebrew's sevenzip) from the demo's installer
# in Frogacuda's TxK-VR-Demo-OpenXR-and-2D-Mod release; checked against tools/jukebox/txkpc_music.sha256.
TXKPC_MUSIC="Assets/sounds/tracks/cleaned"
DEMO="${TXKPC_DEMO:-$ROOT/TxK VR Demo}"
if [ ! -d "$DEMO/$TXKPC_MUSIC" ]; then
  DEMO="$BUILD/txkpc-demo"
  if [ ! -d "$DEMO/$TXKPC_MUSIC" ]; then
    curl -fsSL -o "$BUILD/TxKVRDemoSetup.exe" \
      https://github.com/Frogacuda/TxK-VR-Demo-OpenXR-and-2D-Mod/releases/download/v0.1.1/TxKVRDemoSetup.exe
    rm -rf "$DEMO"
    7zz x -y -o"$DEMO" "$BUILD/TxKVRDemoSetup.exe" "$TXKPC_MUSIC/*.ogg" > /dev/null
    rm -f "$BUILD/TxKVRDemoSetup.exe"
  fi
fi
(cd "$DEMO/$TXKPC_MUSIC" && shasum -a 256 -c --quiet "$ROOT/tools/jukebox/txkpc_music.sha256") ||
  { echo "package_macos: the TxK PC beta's music in $DEMO is not the demo's" >&2; exit 1; }
mkdir -p "$R/jukebox/txkpc"
cut -c 67- tools/jukebox/txkpc_music.sha256 | while IFS= read -r f; do cp "$DEMO/$TXKPC_MUSIC/$f" "$R/jukebox/txkpc/"; done
ICONSET="$OUT/AppIcon.iconset"
mkdir -p "$ICONSET"
for s in 16 32 128 256; do
  sips -z $s $s res/icon.png --out "$ICONSET/icon_${s}x${s}.png" > /dev/null
  [ $s -le 128 ] && sips -z $((s * 2)) $((s * 2)) res/icon.png --out "$ICONSET/icon_${s}x${s}@2x.png" > /dev/null
done
iconutil -c icns "$ICONSET" -o "$R/AppIcon.icns"
rm -rf "$ICONSET"
SHORT="${VERSION#v}"
cat > "$APP/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleName</key><string>Tempest Collection</string>
  <key>CFBundleDisplayName</key><string>Tempest Collection</string>
  <key>CFBundleIdentifier</key><string>io.github.jedeyesniv-art.tempest-collection</string>
  <key>CFBundleExecutable</key><string>tempest</string>
  <key>CFBundleIconFile</key><string>AppIcon</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$SHORT</string>
  <key>CFBundleVersion</key><string>$SHORT</string>
  <key>LSMinimumSystemVersion</key><string>$MINOS</string>
  <key>LSApplicationCategoryType</key><string>public.app-category.arcade-games</string>
  <key>NSHighResolutionCapable</key><true/>
</dict>
</plist>
EOF

# ---- licences and where the source is ----
L="$R/licences"
cp src/t3k_runtime/THIRD-PARTY.txt "$L/Tempest 3000 native attribution.txt"
cp src/vlm/LICENSE-MIT-0.txt "$L/VLM-1 (native) - LICENSE.txt"
cp third_party/mame-libretro/COPYING "$L/MAME (libretro) - COPYING.txt"
cp third_party/vita3k-libretro/COPYING.txt "$L/Vita3K (libretro) - COPYING.txt"
SDL_SRC="$(sed -n 's/^TEMPEST_SDL_SOURCE_DIR:PATH=//p' "$BUILD/CMakeCache.txt")"
[ -f "$SDL_SRC/LICENSE.txt" ] || SDL_SRC="$BUILD/_deps/sdl3-src"
cp "$SDL_SRC/LICENSE.txt" "$L/SDL 3 - LICENSE.txt"
cp "$MOLTENVK/LICENSE" "$L/MoltenVK - LICENSE.txt"
cp third_party/LibAtrac9/LICENSE "$L/LibAtrac9 - LICENSE.txt"
cp tools/jukebox/CREDIT.txt "$L/Jukebox art - CREDIT.txt"
for core in mame-libretro vita3k-libretro; do
  mkdir -p "$L/patches/$core"
  cp third_party/patches/$core/*.patch "$L/patches/$core/"
done
cat > "$L/SOURCE.txt" <<EOF
SOURCE
======

The complete source of this collection - our programs and every change we made to the emulator cores - is in the
Tempest Collection's GitHub repository (https://github.com/jedeyesniv-art/Tempest-Collection), at tag $VERSION:

  src/t3k_runtime/                native Tempest 3000 reconstruction and standalone NUZ / Vorbis readers
  src/t2k_runtime/                native Tempest 2000 (Frogacuda's port, with our changes)
  src/vlm/                        the native VLM-1 light synth (TEMPEST 2500)
  src/                            the launcher and the game programs (t2k_native, t3k, t81, txk)
  third_party/patches/            our changes to MAME and Vita3K (also in patches/ here), applied by
                                  tools/build_mame.sh and tools/build_vita3k.sh to:
                                    MAME (libretro)   https://github.com/libretro/mame at 5f5a0774
                                    Vita3K (libretro) https://github.com/WizzardSK/vita3k-libretro at 29ad0e79
  third_party/LibAtrac9/          LibAtrac9 (MIT), unmodified: the jukebox's ATRAC9 decoder (TxK's music)
  Resources/jukebox/txkpc/       the music of Llamasoft's free January 2015 TxK VR demo (TxK's PC beta), as its
                                installer has it (github.com/Frogacuda/TxK-VR-Demo-OpenXR-and-2D-Mod)
  SDL 3.4.16 is used unmodified. libMoltenVK.dylib is MoltenVK $(brew list --versions molten-vk | awk '{print $2}')
  (https://github.com/KhronosGroup/MoltenVK) as Homebrew builds it, unmodified.

The cores (tempest_libretro.dylib, vita3k_libretro.dylib) are under the GPL; the licence texts are in this folder.
EOF

cat > "$STAGE/README.txt" <<EOF
TEMPEST COLLECTION $VERSION FOR macOS (Apple Silicon, macOS $MINOS or later)
=========================================================================

Drag "Tempest Collection.app" to Applications and open it.

The app is not signed by Apple (no paid developer account), so macOS stops it the first time: open System Settings >
Privacy & Security, scroll down and click "Open Anyway" next to Tempest Collection (on older macOS, right-click the
app and choose Open). macOS remembers the choice.

The games are not included. On its first start the app makes this folder for them:

  ~/Library/Application Support/Tempest Collection/game/

(in Finder: Go > Go to Folder..., and paste the path). Put the same files there as on Windows; the launcher says what
each game needs:

  TEMPEST (1981 arcade)       tempest.zip      (MAME 0.289 romset)
  TEMPEST 2000                <name>.jag       (the Jaguar cartridge image, the name containing "Tempest")
  TEMPEST 2500                VirtualLightMachine.jag as well (free from github.com/mwenge/vlm/releases)
  TEMPEST 3000                <name>.iso or .nuz  (the Nuon disc image, the name containing "Tempest")
  TxK (PS Vita)               the game's folder (e.g. PCSE00397, with eboot.bin) or its .pkg, and the Vita firmware
                              PSVUPDAT.PUP + PSP2UPDAT.PUP (free from Sony) in a vita_firmware folder
                              beside game/

The jukebox has the soundtrack of TxK's 2015 PC beta built in (from the free January 2015 TxK VR demo); the
other games' music comes from their files above.

Settings, saves and logs go in userdata/ in the same folder; replacing the app keeps them. Space Giraffe, Tempest 4000
and the TxK PC beta are Windows programs: on the Mac they run through CrossOver with the Windows release.

Licences and the source: Tempest Collection.app/Contents/Resources/licences/ (right-click the app, Show Package
Contents).
EOF

# ---- the check: nothing but the programs, art and licences ----
bad="$(find "$STAGE" \( -iname '*.jag' -o -iname '*.j64' -o -iname '*.rom' -o -iname '*.iso' -o -iname '*.mdf' \
  -o -iname '*.mds' -o -iname '*.nuz' -o -iname '*.chd' -o -iname '*.pup' -o -iname '*.pkg' -o -iname '*.zrif' \
  -o -iname '*.rif' -o -iname '*.state' -o -iname '*.eeprom' -o -iname '*.bak' -o -iname '*.zip' -o -iname '*.7z' \
  -o -iname 'eboot.bin' -o -iname 'param.sfo' -o -iname '*_settings.txt' \
  -o \( -type d \( -name game -o -name userdata -o -name system -o -name vita_firmware -o -name 'PCS*' \) \) \) -print)"
if [ -n "$bad" ]; then
  printf '%s\n' "$bad" | sed 's/^/  NOT ALLOWED: /' >&2
  echo "package_macos: game, firmware or player files in the package" >&2
  exit 1
fi
for f in "$APP"/Contents/MacOS/*; do   # every program and core: arm64, and nothing outside macOS itself
  lipo -archs "$f" | grep -qx arm64 || { echo "package_macos: $f is not arm64" >&2; exit 1; }
  minos="$(vtool -show-build "$f" | awk '$1 == "minos" { print $2; exit }')"   # (MoltenVK is Homebrew's build)
  if [ -z "$minos" ] || ! awk -v a="$minos" -v b="$MINOS" 'BEGIN { split(a, x, "."); split(b, y, ".");
       for (i = 1; i <= 3; i++) if (x[i] + 0 != y[i] + 0) exit x[i] + 0 > y[i] + 0; exit 0 }'; then
    echo "package_macos: $f needs macOS ${minos:-?}, newer than $MINOS" >&2
    exit 1
  fi
  if otool -L "$f" | tail -n +2 | grep -v -e '^[[:space:]]*/System/Library/' -e '^[[:space:]]*/usr/lib/' \
       | grep -v -F "$(basename "$f")" | grep -q .; then
    otool -L "$f" >&2
    echo "package_macos: $f links a library macOS does not have" >&2
    exit 1
  fi
done

# ---- sign (ad hoc) and zip ----
for f in "$APP"/Contents/MacOS/*.dylib "$APP"/Contents/MacOS/t2k_native "$APP"/Contents/MacOS/t3k \
         "$APP"/Contents/MacOS/t81 "$APP"/Contents/MacOS/txk; do
  codesign --force --sign - --timestamp=none "$f"
done
codesign --force --sign - --timestamp=none "$APP"
codesign --verify --deep --strict "$APP"
(cd "$OUT" && ditto -c -k --keepParent "$(basename "$STAGE")" "$ZIP")
echo "package_macos: $ZIP ($(du -h "$ZIP" | cut -f1))"
