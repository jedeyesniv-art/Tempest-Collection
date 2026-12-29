// jukebox.h - TEMPEST JUKEBOX: the soundtracks of Tempest 2000, Tempest 3000, TxK and TxK's 2015 PC beta, played by
// the launcher from the game files:
//   Tempest 2000: the cartridge's 7 ProTracker tunes, played by native T2K's tracker (jukebox_t2k.cpp)
//   Tempest 3000: the disc's 19 music tracks, Ogg Vorbis in the .nuz (or the .iso's raw 32 kHz PCM)
//   TxK:          its 21 ATRAC9 tracks, decrypted out of the game folder once by txk --export-music into
//                 <data>/jukebox/txk (the dump is encrypted; the Vita3K core decrypts it, core patch 0009)
//   TxK PC beta:  its 21 Ogg Vorbis tracks, plain files in the demo's folder (the Windows release ships it), or the
//                 Mac .app's own copy (Contents/Resources/jukebox/txkpc, package_macos.sh). Mostly the Vita's
//                 tracks, but not all: a game of its own in the list.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace jukebox {

enum class Game { T2K = 0, T3K = 1, TxK = 2, TxKPC = 3 };
constexpr int kGames = 4;

struct Track {
  Game game;
  std::string title;
  int number = 0;              // within its game, from 1
  enum class Kind { T2kModule, Vorbis, RawBe, At9 } kind = Kind::T2kModule;
  std::filesystem::path file;  // the cartridge, disc image, .at9 or .ogg
  uint64_t offset = 0, size = 0;
  int index = 0;               // T2K: the module
};

struct Library {
  std::vector<Track> tracks;             // in game order: T2K, T3K, TxK, TxK PC beta
  std::string missing[kGames];           // why a game has no tracks ("" = it has them)
  std::filesystem::path txk_game;        // TxK's encrypted game folder, when its music is not exported yet
  std::filesystem::path txk_music;       // where txk --export-music puts it
};

// The tracks in the data folder (app_paths.h Data()).
Library Scan(const std::filesystem::path& base);
const char* GameName(Game g);   // "TEMPEST 2000"

// ---- playback (an SDL audio stream of its own; SDL audio must be initialised) ----
bool Play(const Track& t, std::string* err);   // stops what was playing
void Stop();
void SetPaused(bool paused);
bool Paused();
bool Active();     // a track is loaded (playing or paused) and not finished
bool Finished();   // the loaded track played to its end (cleared by Play / Stop)
double Position(); // seconds into the track
double Length();   // its length in seconds; -1 = not known yet
void SetVolume(float v);   // 0 .. 1
void Shutdown();

float Level();      // the music's loudness just now, 0 .. 1 (the page's lights)

// Each track's length, found on a thread of its own (a Tempest 2000 tune is played through silently to its loop:
// ~1 s each): MeasureLengths starts on the library's tracks not measured yet; TrackLength = -1 until it is known.
void MeasureLengths(const Library& lib);
double TrackLength(const Track& t);

// What plays next: the library's tracks that are in the list (all, at first), in order or shuffled; repeat off, the
// whole list again, or the one track again.
class Playlist {
 public:
  enum Repeat { kOff = 0, kList = 1, kTrack = 2 };
  void Resize(size_t n);                      // new tracks are in the list
  bool In(size_t i) const { return i < in_.size() && in_[i]; }
  void Set(size_t i, bool on);
  void Only(const Library& lib, int game);    // -1: every track; else that game's only
  int Matches(const Library& lib) const;      // the quick button that describes the list: -1 all, a game, -2 none
  void SetShuffle(bool on);
  bool shuffle() const { return shuffle_; }
  int repeat = kOff;
  // The track after / before `current` (-1 = none playing); by_user: Next / Previous pressed (wraps at the ends, and
  // goes on from a repeated track). -1 = nothing more to play.
  int Next(int current, bool by_user);
  int Prev(int current);

 private:
  void Order();
  std::vector<bool> in_;
  std::vector<int> order_;
  bool shuffle_ = false, stale_ = true;
  uint64_t seed_ = 0x9e3779b97f4a7c15ull;
};

// Tests: the track's first `seconds` (0 = all of it) written as a 16-bit stereo WAV at its own rate.
bool RenderWav(const Track& t, const std::filesystem::path& out, double seconds, std::string* err);

}  // namespace jukebox
