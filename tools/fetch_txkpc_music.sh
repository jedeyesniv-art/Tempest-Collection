#!/bin/sh
# The jukebox's TxK PC beta music for the Mac .app (src/jukebox.h): the 21 Ogg Vorbis files of the free January 2015
# TxK VR demo, into <dir>/Assets/sounds/tracks/cleaned, checked against tools/jukebox/txkpc_music.sha256.
#   tools/fetch_txkpc_music.sh <dir>            (files already there: only checked)
#   tools/fetch_txkpc_music.sh <dir> <out.tar>  (and a tar of them: the release asset below, made once)
# From the repo's "txkpc-music" release (txkpc-music.tar: the files alone, never in git), else unpacked (7-Zip:
# Homebrew's sevenzip) from the demo's 151 MB installer in Frogacuda's TxK-VR-Demo-OpenXR-and-2D-Mod release.
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
DIR="$1"
MUSIC="Assets/sounds/tracks/cleaned"
ASSET="${TXKPC_MUSIC_URL:-https://github.com/jedeyesniv-art/Tempest-Collection/releases/download/txkpc-music/txkpc-music.tar}"
SETUP="https://github.com/Frogacuda/TxK-VR-Demo-OpenXR-and-2D-Mod/releases/download/v0.1.1/TxKVRDemoSetup.exe"
if [ ! -d "$DIR/$MUSIC" ]; then
  rm -rf "$DIR"
  mkdir -p "$DIR/$MUSIC"
  if curl -fsSL -o "$DIR/music.tar" "$ASSET"; then
    tar -xf "$DIR/music.tar" -C "$DIR/$MUSIC"
  else
    echo "fetch_txkpc_music: no txkpc-music release asset; unpacking the demo's installer" >&2
    curl -fsSL -o "$DIR/TxKVRDemoSetup.exe" "$SETUP"
    7zz x -y -o"$DIR" "$DIR/TxKVRDemoSetup.exe" "$MUSIC/*.ogg" > /dev/null
  fi
  rm -f "$DIR/music.tar" "$DIR/TxKVRDemoSetup.exe"
fi
(CDPATH= cd -- "$DIR/$MUSIC" && shasum -a 256 -c --quiet "$ROOT/tools/jukebox/txkpc_music.sha256") ||
  { echo "fetch_txkpc_music: the music in $DIR is not the demo's" >&2; exit 1; }
if [ $# -ge 2 ]; then
  OUT="$(CDPATH= cd -- "$(dirname -- "$2")" && pwd)/$(basename -- "$2")"
  (CDPATH= cd -- "$DIR/$MUSIC" && cut -c 67- "$ROOT/tools/jukebox/txkpc_music.sha256" | COPYFILE_DISABLE=1 xargs tar -cf "$OUT")
fi
