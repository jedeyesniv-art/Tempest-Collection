// jukebox.cpp - see jukebox.h.
#include "jukebox.h"

#include "jukebox_sources.h"
#include "app_paths.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <random>
#include <map>
#include <memory>
#include <atomic>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;

namespace jukebox {
namespace {

std::string Lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// A path as UTF-8 (path::string() throws on Windows for a name its code page can't hold).
std::string Utf8(const fs::path& p) {
  const auto u = p.u8string();
  return std::string(u.begin(), u.end());
}

uint32_t Le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
uint64_t Le64(const uint8_t* p) { return Le32(p) | uint64_t(Le32(p + 4)) << 32; }
uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

bool ReadAt(std::ifstream& f, uint64_t off, void* buf, size_t n) {
  f.clear();
  f.seekg(std::streamoff(off));
  f.read(static_cast<char*>(buf), std::streamsize(n));
  return size_t(f.gcount()) == n;
}

// The folders the games' files are looked for in (as the launcher's checks: the data folder, its game\, and the
// Windows layouts' folder two up).
std::vector<fs::path> Folders(const fs::path& base) { return {base / "game", base, base.parent_path().parent_path()}; }

// ---- Tempest 2000: the supported cartridge (as native T2K checks it) ----

// The cartridge's 7 modules (play_module's index; their own song names in the comments), named by where the game
// plays them and in the order a game first does: tune 1 on the title; the levels' tune by web group from the table at
// $811118 (5 2 6 7, again from level 65: level_setup.cpp); tune 3 in the flat ring bonus rounds, tune 4 in the
// tunnel (bonus_course.cpp).
struct T2kTune { int index; const char* title; };
const T2kTune kT2kTunes[] = {
    {0, "TITLE THEME"},          // "wierd"
    {4, "LEVELS 1-16"},          // "tune4"
    {2, "BONUS ROUND"},          // "floaty"
    {1, "LEVELS 17-32"},         // "temp20"
    {3, "TUNNEL BONUS ROUND"},   // "reggadelia"
    {5, "LEVELS 33-48"},         // "temp16"
    {6, "LEVELS 49-64"},         // "thrash5"
};

fs::path FindT2kCartridge(const fs::path& base) {
  for (const fs::path& d : Folders(base)) {
    std::error_code ec;
    for (auto& e : fs::directory_iterator(d, ec)) {
      const std::string ext = Lower(Utf8(e.path().extension()));
      if ((ext != ".jag" && ext != ".j64" && ext != ".rom") || Utf8(e.path().filename()).rfind("._", 0) == 0) continue;
      if (e.file_size(ec) != 0x200000) continue;
      std::ifstream f(e.path(), std::ios::binary);
      std::vector<uint8_t> data(0x200000);
      if (!f.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size()))) continue;
      uint64_t hash = 14695981039346656037ull;
      for (uint8_t b : data) hash = (hash ^ b) * 1099511628211ull;
      if (hash == 0x0030407d0269ce03ull) return e.path();
    }
  }
  return {};
}

// ---- Tempest 3000: the disc (as the launcher's FindT3kDisc: .nuz preferred, else the .iso) ----

void ScanT3k(const fs::path& base, Library* lib) {
  fs::path nuz, iso;
  for (const fs::path& d : {base, base / "game", base.parent_path().parent_path() / "Nuance_067"}) {
    std::error_code ec;
    for (auto& e : fs::directory_iterator(d, ec)) {
      const std::string ext = Lower(Utf8(e.path().extension())), name = Lower(Utf8(e.path().filename()));
      if ((name.find("tempest") == std::string::npos && name.find("t3k") == std::string::npos) || name.rfind("._", 0) == 0)
        continue;
      if (ext == ".nuz" && nuz.empty()) nuz = e.path();
      if (ext == ".iso" && iso.empty()) iso = e.path();
    }
  }
  const auto add = [&](Track::Kind kind, const fs::path& file, uint64_t off, uint64_t size) {
    Track t{Game::T3K};
    t.number = int(std::count_if(lib->tracks.begin(), lib->tracks.end(), [](const Track& x) { return x.game == Game::T3K; })) + 1;
    char title[32];
    std::snprintf(title, sizeof title, "TRACK %02d", t.number);
    t.title = title;
    t.kind = kind;
    t.file = file;
    t.offset = off;
    t.size = size;
    lib->tracks.push_back(t);
  };
  if (!nuz.empty()) {   // the .nuz's segments (disc_image.h): its Ogg Vorbis ones are the 19 tracks, in disc order
    std::ifstream f(nuz, std::ios::binary);
    uint8_t h[32];
    if (ReadAt(f, 0, h, sizeof h) && std::memcmp(h, "LLNUONZ1", 8) == 0) {
      const uint32_t count = Le32(h + 16);
      std::vector<uint8_t> segs(size_t(count) * 32);
      if (count < 100000 && ReadAt(f, 32, segs.data(), segs.size()))
        for (uint32_t i = 0; i < count; ++i)
          if (Le32(&segs[32 * i + 8]) == 1) add(Track::Kind::Vorbis, nuz, Le64(&segs[32 * i + 16]), Le64(&segs[32 * i + 24]));
    }
    if (!lib->tracks.empty() && lib->tracks.back().game == Game::T3K) return;
  }
  if (iso.empty()) {
    lib->missing[1] = "NEEDS THE TEMPEST 3000 DISC (.NUZ OR .ISO) IN THE GAME FOLDER";
    return;
  }
  // The .iso: nuon.dat's tracks by the table in nuon.run (t3k_compress.cpp), 16-bit big-endian stereo at 32 kHz.
  std::ifstream f(iso, std::ios::binary);
  uint8_t pvd[2048];
  if (!ReadAt(f, 16 * 2048, pvd, sizeof pvd) || std::memcmp(pvd + 1, "CD001", 5) != 0) return;
  struct E { uint32_t lba, size; };
  std::map<std::string, E> files;
  std::vector<std::pair<std::string, E>> dirs{{"", {Le32(pvd + 158), Le32(pvd + 166)}}};
  for (size_t k = 0; k < dirs.size() && k < 64; ++k) {
    const auto [path, dir] = dirs[k];
    std::vector<uint8_t> d(dir.size);
    if (!ReadAt(f, uint64_t(dir.lba) * 2048, d.data(), d.size())) continue;
    for (size_t i = 0; i < d.size();) {
      const uint8_t n = d[i];
      if (n == 0) { i = (i / 2048 + 1) * 2048; continue; }
      if (i + 33 > d.size() || i + n > d.size()) break;
      std::string name(reinterpret_cast<const char*>(&d[i + 33]), d[i + 32]);
      const E e{Le32(&d[i + 2]), Le32(&d[i + 10])};
      const bool is_dir = d[i + 25] & 2;
      i += n;
      if (name.size() == 1 && (name[0] == 0 || name[0] == 1)) continue;
      name = Lower(name.substr(0, name.find(';')));
      if (is_dir) dirs.push_back({path + "/" + name, e});
      else files[path + "/" + name] = e;
    }
  }
  const auto dat = files.find("/nuon/nuon.dat"), run = files.find("/nuon/nuon.run");
  if (dat == files.end() || run == files.end()) return;
  uint8_t tb[8 * 19];
  if (!ReadAt(f, uint64_t(run->second.lba) * 2048 + 0x104340, tb, sizeof tb)) return;
  std::vector<std::pair<uint32_t, uint32_t>> blocks;
  for (int i = 0; i < 19; ++i) blocks.push_back({Be32(tb + 8 * i), Be32(tb + 8 * i + 4)});
  std::sort(blocks.begin(), blocks.end());
  for (auto [b0, b1] : blocks)
    if (b1 > b0 && uint64_t(b1) * 2048 <= dat->second.size)
      add(Track::Kind::RawBe, iso, (uint64_t(dat->second.lba) + b0) * 2048, uint64_t(b1 - b0) * 2048);
}

// ---- TxK: its .at9 music, decrypted ----

// Names for the files (their stems, lower case); others are made from the stem ("SpaceFlight" -> "SPACE FLIGHT").
const std::map<std::string, std::string> kTxkTitles = {
    {"youlikeitfinal", "YOU LIKE IT"}, {"consciousnessfinal", "CONSCIOUSNESS"}, {"fridgeanfinal", "FRIDGEAN"},
    {"nebulalostfinal", "NEBULA LOST"}, {"spaceiseverything", "SPACE IS EVERYTHING"},
    {"flossiesfrolic", "FLOSSIE'S FROLIC"}, {"hypertest2", "HYPERTEST 2"}, {"musicarena", "MUSIC ARENA"},
    {"machinecode", "MACHINE CODE"}, {"wanderinghalls", "WANDERING HALLS"}, {"ginswigger", "GINSWIGGER"},
    {"t2kb2", "T2KB2"}, {"t2k3b2", "T2K3B2"},   // (the PC beta's: what the names mean is not known)
    {"mooing", "MOOING"}};

std::string TxkTitle(const std::string& stem) {
  const auto it = kTxkTitles.find(Lower(stem));
  if (it != kTxkTitles.end()) return it->second;
  std::string t;
  for (size_t i = 0; i < stem.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(stem[i]);
    if (i > 0 && std::isupper(c) && !std::isupper(static_cast<unsigned char>(stem[i - 1]))) t += ' ';
    t += char(std::toupper(c));
  }
  return t;
}

bool IsRiff(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  char h[4] = {};
  return f.read(h, 4) && std::memcmp(h, "RIFF", 4) == 0;
}

// The title's music first, then by name.
void SortTxk(std::vector<fs::path>* files) {
  std::sort(files->begin(), files->end(), [](const fs::path& a, const fs::path& b) {
    const bool ta = Lower(Utf8(a.stem())) == "youlikeitfinal", tb = Lower(Utf8(b.stem())) == "youlikeitfinal";
    if (ta != tb) return ta;
    return TxkTitle(Utf8(a.stem())) < TxkTitle(Utf8(b.stem()));
  });
}

void ScanTxk(const fs::path& base, Library* lib) {
  lib->txk_music = base / "jukebox" / "txk";
  fs::path game;
  for (const fs::path& d : Folders(base)) {
    std::error_code ec;
    for (auto& e : fs::directory_iterator(d, ec))
      if (e.is_directory(ec) && Utf8(e.path().filename()).rfind("PCS", 0) == 0 && fs::exists(e.path() / "eboot.bin", ec) &&
          fs::is_directory(e.path() / "assets", ec)) {
        game = e.path();
        break;
      }
    if (!game.empty()) break;
  }
  // The exported music, else the game's own files when they are not encrypted (an extracted, decrypted dump).
  std::vector<fs::path> files;
  for (const fs::path& d : {lib->txk_music, game.empty() ? fs::path() : game / "assets"}) {
    std::error_code ec;
    if (d.empty() || !fs::is_directory(d, ec)) continue;
    for (auto& e : fs::directory_iterator(d, ec))
      if (Lower(Utf8(e.path().extension())) == ".at9" && IsRiff(e.path())) files.push_back(e.path());
    if (!files.empty()) break;
  }
  if (files.empty()) {
    if (!game.empty()) {
      lib->txk_game = game;
      lib->missing[2] = "TXK'S MUSIC IS ENCRYPTED IN ITS GAME FOLDER: PRESS Y TO DECRYPT IT (ONCE)";
    } else {
      lib->missing[2] = "NEEDS THE TXK GAME FOLDER (E.G. PCSB00494) IN THE GAME FOLDER";
    }
    return;
  }
  // In order (SortTxk); a file the same as one before it (same size and bytes) once.
  SortTxk(&files);
  std::map<uint64_t, std::vector<fs::path>> by_size;
  int number = 0;
  for (const fs::path& p : files) {
    std::error_code ec;
    const uint64_t size = fs::file_size(p, ec);
    bool same = false;
    for (const fs::path& q : by_size[size]) {
      std::ifstream a(p, std::ios::binary), b(q, std::ios::binary);
      same = std::equal(std::istreambuf_iterator<char>(a), {}, std::istreambuf_iterator<char>(b), {});
      if (same) break;
    }
    if (same) continue;
    by_size[size].push_back(p);
    Track t{Game::TxK};
    t.number = ++number;
    t.title = TxkTitle(Utf8(p.stem()));
    t.kind = Track::Kind::At9;
    t.file = p;
    lib->tracks.push_back(t);
  }
}

// ---- TxK's 2015 PC beta: its Ogg Vorbis music, plain files ----

// Compared with the Vita's by their sound (2026-12-29): 15 the same, Limaverse / Limaworld = the Vita's B2 / B3,
// its Space Is Everything a shorter edit (2:58, the Vita's 3:26); T2KB2, T2K3B2 and TAM only here (Hypertest 2,
// Mooing and Wandering Halls only on the Vita). So: a game of its own, all 21.
void ScanTxkPc(const fs::path& base, Library* lib) {
  std::vector<fs::path> dirs;
  for (const fs::path& d : Folders(base)) dirs.push_back(d / "TxK VR Demo" / "Assets" / "sounds" / "tracks" / "cleaned");
  dirs.push_back(apppaths::Resources() / "jukebox" / "txkpc");   // (the Mac .app's copy)
  std::vector<fs::path> files;
  for (const fs::path& d : dirs) {
    std::error_code ec;
    if (!fs::is_directory(d, ec)) continue;
    for (auto& e : fs::directory_iterator(d, ec))
      if (Lower(Utf8(e.path().extension())) == ".ogg") files.push_back(e.path());
    if (!files.empty()) break;
  }
  if (files.empty()) {
    lib->missing[3] = "NEEDS TXK'S 2015 PC BETA (THE \"TXK VR DEMO\" FOLDER) IN THE GAME FOLDER";
    return;
  }
  SortTxk(&files);
  int number = 0;
  for (const fs::path& p : files) {
    std::error_code ec;
    Track t{Game::TxKPC};
    t.number = ++number;
    t.title = TxkTitle(Utf8(p.stem()));
    t.kind = Track::Kind::Vorbis;
    t.file = p;
    t.size = fs::file_size(p, ec);
    lib->tracks.push_back(t);
  }
}

std::unique_ptr<Source> Open(const Track& t, std::string* err) {
  switch (t.kind) {
    case Track::Kind::T2kModule: {
      static std::map<std::string, std::shared_ptr<const std::vector<uint8_t>>> roms;   // (one copy, kept)
      static std::mutex roms_lock;   // (opened by the player and the length thread)
      std::lock_guard<std::mutex> hold(roms_lock);
      auto& rom = roms[Utf8(t.file)];
      if (!rom) {
        auto data = std::make_shared<std::vector<uint8_t>>(0x200000);
        std::ifstream f(t.file, std::ios::binary);
        if (!f.read(reinterpret_cast<char*>(data->data()), std::streamsize(data->size()))) {
          if (err) *err = "can't read " + Utf8(t.file.filename());
          return nullptr;
        }
        rom = data;
      }
      try {
        return MakeT2kTune(rom, t.index);
      } catch (const std::exception& e) {
        if (err) *err = std::string("Tempest 2000 tune: ") + e.what();
        return nullptr;
      }
    }
    case Track::Kind::Vorbis: return MakeVorbis(t.file, t.offset, t.size, err);
    case Track::Kind::RawBe: return MakeRawBe(t.file, t.offset, t.size, 32000, err);
    case Track::Kind::At9: return MakeAt9(t.file, err);
  }
  return nullptr;
}

// ---- playback: the source is read on SDL's audio thread (the stream's get callback), under g_lock ----

std::mutex g_lock;
std::unique_ptr<Source> g_src;
SDL_AudioDeviceID g_dev = 0;
SDL_AudioStream* g_stream = nullptr;
// (SDL calls Feed with the stream's own lock held: never call into the stream while holding g_lock)
std::atomic<uint64_t> g_frames{0};   // read from the source so far
std::atomic<bool> g_finished{false};
std::atomic<float> g_level{0.f};
float g_gain = 1.f;   // the playing game's (kGameGain)
bool g_paused = false;

// Each game's soundtrack brought to about the same loudness (RMS of whole tracks measured here: Tempest 2000's
// tracker ~2,000, Tempest 3000 ~5,500, TxK ~6,500, its PC beta the same; clipped where a peak would pass full scale).
constexpr float kGameGain[kGames] = {2.4f, 1.f, 0.85f, 0.85f};
float g_volume = 1.f;
std::vector<int16_t> g_buf;

void SDLCALL Feed(void*, SDL_AudioStream* stream, int additional, int) {
  std::lock_guard<std::mutex> hold(g_lock);
  if (!g_src || g_finished) return;
  int frames = std::max(additional / 4, 1024);
  g_buf.resize(size_t(frames) * 2);
  const int got = g_src->Read(g_buf.data(), frames);
  double sum = 0;
  for (int i = 0; i < 2 * got; ++i) {
    const float v = std::clamp(g_buf[size_t(i)] * g_gain, -32768.f, 32767.f);
    g_buf[size_t(i)] = int16_t(v);
    sum += double(v) * v;
  }
  if (got > 0) g_level = float(std::min(1.0, std::sqrt(sum / (2.0 * got)) / 12000.0));
  if (got > 0) SDL_PutAudioStreamData(stream, g_buf.data(), got * 4);
  g_frames += uint64_t(got);
  if (got < frames) g_finished = true;
}

}  // namespace

const char* GameName(Game g) {
  switch (g) {
    case Game::T2K: return "TEMPEST 2000";
    case Game::T3K: return "TEMPEST 3000";
    case Game::TxK: return "TxK";
    case Game::TxKPC: return "TxK PC BETA";
  }
  return "";
}

Library Scan(const fs::path& base) {
  Library lib;
  const fs::path jag = FindT2kCartridge(base);
  if (jag.empty()) lib.missing[0] = "NEEDS THE TEMPEST 2000 CARTRIDGE IMAGE (.JAG) IN THE GAME FOLDER";
  for (int i = 0; !jag.empty() && i < int(std::size(kT2kTunes)); ++i) {
    Track t{Game::T2K};
    t.number = i + 1;
    t.title = kT2kTunes[i].title;
    t.kind = Track::Kind::T2kModule;
    t.file = jag;
    t.index = kT2kTunes[i].index;
    lib.tracks.push_back(t);
  }
  ScanT3k(base, &lib);
  ScanTxk(base, &lib);
  ScanTxkPc(base, &lib);
  return lib;
}

bool Play(const Track& t, std::string* err) {
  Stop();
  std::unique_ptr<Source> src = Open(t, err);
  if (!src) return false;
  if (!SDL_WasInit(SDL_INIT_AUDIO)) SDL_InitSubSystem(SDL_INIT_AUDIO);
  if (!g_dev) g_dev = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
  if (!g_dev) {
    if (err) *err = std::string("no sound device: ") + SDL_GetError();
    return false;
  }
  const SDL_AudioSpec in{SDL_AUDIO_S16, 2, src->Rate()};
  SDL_AudioSpec out{};
  SDL_GetAudioDeviceFormat(g_dev, &out, nullptr);
  SDL_AudioStream* s = SDL_CreateAudioStream(&in, &out);
  if (!s) {
    if (err) *err = SDL_GetError();
    return false;
  }
  {
    std::lock_guard<std::mutex> hold(g_lock);
    g_src = std::move(src);
    g_gain = kGameGain[int(t.game)];
    g_frames = 0;
    g_finished = false;
    g_paused = false;
  }
  SDL_SetAudioStreamGain(s, g_volume);
  SDL_SetAudioStreamGetCallback(s, Feed, nullptr);
  SDL_BindAudioStream(g_dev, s);
  g_stream = s;
  SDL_ResumeAudioDevice(g_dev);
  return true;
}

void Stop() {
  if (g_stream) {
    SDL_DestroyAudioStream(g_stream);   // (waits for a callback that is running)
    g_stream = nullptr;
  }
  std::lock_guard<std::mutex> hold(g_lock);
  g_src.reset();
  g_finished = false;
  g_paused = false;
  g_frames = 0;
}

void SetPaused(bool paused) {
  if (!g_dev || !g_stream) return;
  g_paused = paused;
  if (paused) SDL_PauseAudioDevice(g_dev);
  else SDL_ResumeAudioDevice(g_dev);
}

bool Paused() { return g_stream && g_paused; }

bool Active() {
  bool loaded;
  {
    std::lock_guard<std::mutex> hold(g_lock);
    loaded = g_src != nullptr;
  }
  return loaded && !Finished();
}

bool Finished() {
  // finished = the source ran out and the stream has played what it was given
  if (!g_stream) return false;
  return g_finished && SDL_GetAudioStreamQueued(g_stream) == 0;
}

double Position() {
  if (!g_stream) return 0;
  const double queued = SDL_GetAudioStreamQueued(g_stream) / 4.0;   // (roughly: the stream's input format)
  std::lock_guard<std::mutex> hold(g_lock);
  if (!g_src) return 0;
  return std::max(0.0, (double(g_frames) - queued) / g_src->Rate());
}

double Length() {
  std::lock_guard<std::mutex> hold(g_lock);
  return g_src ? g_src->Length() : -1;
}

float Level() { return Active() && !Paused() ? g_level.load() : 0.f; }

void SetVolume(float v) {
  g_volume = std::clamp(v, 0.f, 1.f);
  if (g_stream) SDL_SetAudioStreamGain(g_stream, g_volume);
}

// ---- track lengths ----

std::mutex g_len_lock;
std::map<std::string, double> g_lengths;   // by LengthKey
std::thread g_measurer;
std::atomic<bool> g_measure_stop{false};

std::string LengthKey(const Track& t) {
  return Utf8(t.file) + "#" + std::to_string(t.offset) + "#" + std::to_string(t.index);
}

double Measure(const Track& t) {
  std::unique_ptr<Source> src = Open(t, nullptr);
  if (!src) return -1;
  double len = src->Length();
  std::vector<int16_t> buf(2 * 8192);
  uint64_t frames = 0;
  while (len < 0 && !g_measure_stop) {   // (Tempest 2000: known at the loop; else to the end)
    const int got = src->Read(buf.data(), 8192);
    frames += uint64_t(std::max(got, 0));
    len = src->Length();
    if (got < 8192 && len < 0) len = double(frames) / src->Rate();
  }
  return g_measure_stop ? -1 : len;
}

void StopMeasuring() {
  g_measure_stop = true;
  if (g_measurer.joinable()) g_measurer.join();
  g_measure_stop = false;
}

void MeasureLengths(const Library& lib) {
  std::vector<Track> todo;
  {
    std::lock_guard<std::mutex> hold(g_len_lock);
    for (const Track& t : lib.tracks)
      if (!g_lengths.count(LengthKey(t))) todo.push_back(t);
  }
  if (todo.empty()) return;
  StopMeasuring();   // (a run still going: the new one takes what it left)
  g_measurer = std::thread([todo] {
    for (const Track& t : todo) {
      if (g_measure_stop) return;
      const double len = Measure(t);
      if (g_measure_stop) return;
      std::lock_guard<std::mutex> hold(g_len_lock);
      g_lengths[LengthKey(t)] = len;
    }
  });
}

double TrackLength(const Track& t) {
  std::lock_guard<std::mutex> hold(g_len_lock);
  const auto it = g_lengths.find(LengthKey(t));
  return it == g_lengths.end() ? -1 : it->second;
}

void Shutdown() {
  StopMeasuring();
  Stop();
  if (g_dev) SDL_CloseAudioDevice(g_dev);
  g_dev = 0;
}

// ---- the playlist ----

void Playlist::Resize(size_t n) {
  in_.resize(n, true);
  stale_ = true;
}

void Playlist::Set(size_t i, bool on) {
  if (i < in_.size() && in_[i] != on) {
    in_[i] = on;
    stale_ = true;
  }
}

void Playlist::Only(const Library& lib, int game) {
  in_.assign(lib.tracks.size(), false);
  for (size_t i = 0; i < lib.tracks.size(); ++i) in_[i] = game < 0 || int(lib.tracks[i].game) == game;
  stale_ = true;
}

int Playlist::Matches(const Library& lib) const {
  bool all = true, none = true;
  int only = -3;   // (-3: not one game)
  for (size_t i = 0; i < lib.tracks.size() && i < in_.size(); ++i) {
    all = all && in_[i];
    none = none && !in_[i];
  }
  if (all) return -1;
  if (none) return -2;
  for (int g = 0; g < kGames; ++g) {
    bool same = true;
    for (size_t i = 0; i < lib.tracks.size() && i < in_.size(); ++i) same = same && in_[i] == (int(lib.tracks[i].game) == g);
    if (same) only = g;
  }
  return only;
}

void Playlist::SetShuffle(bool on) {
  shuffle_ = on;
  stale_ = true;
}

void Playlist::Order() {
  order_.clear();
  for (size_t i = 0; i < in_.size(); ++i)
    if (in_[i]) order_.push_back(int(i));
  if (shuffle_) {
    seed_ ^= SDL_GetTicksNS();
    std::mt19937_64 rng(seed_);
    std::shuffle(order_.begin(), order_.end(), rng);
  }
  stale_ = false;
}

int Playlist::Next(int current, bool by_user) {
  if (repeat == kTrack && !by_user && current >= 0) return current;
  if (stale_) Order();
  if (order_.empty()) return -1;
  const auto it = std::find(order_.begin(), order_.end(), current);
  size_t k;
  if (it != order_.end()) k = size_t(it - order_.begin()) + 1;
  else if (shuffle_ || current < 0) k = 0;
  else k = size_t(std::upper_bound(order_.begin(), order_.end(), current) - order_.begin());   // (in order: sorted)
  if (k >= order_.size()) {
    if (repeat == kOff && !by_user) return -1;
    if (shuffle_) {   // a new order for the next time round, not starting with the track just played
      Order();
      if (order_.size() > 1 && order_.front() == current) std::swap(order_.front(), order_.back());
    }
    k = 0;
  }
  return order_[k];
}

int Playlist::Prev(int current) {
  if (stale_) Order();
  if (order_.empty()) return -1;
  const auto it = std::find(order_.begin(), order_.end(), current);
  if (it == order_.end()) {
    if (shuffle_ || current < 0) return order_.back();
    const auto lower = std::lower_bound(order_.begin(), order_.end(), current);
    return lower == order_.begin() ? order_.back() : *(lower - 1);
  }
  return it == order_.begin() ? order_.back() : *(it - 1);
}

bool RenderWav(const Track& t, const fs::path& out, double seconds, std::string* err) {
  std::unique_ptr<Source> src = Open(t, err);
  if (!src) return false;
  const int rate = src->Rate();
  const uint64_t limit = seconds > 0 ? uint64_t(seconds * rate) : UINT64_MAX;
  std::vector<int16_t> pcm, buf(8192);
  for (uint64_t n = 0; n < limit;) {
    const int want = int(std::min<uint64_t>(4096, limit - n));
    const int got = src->Read(buf.data(), want);
    pcm.insert(pcm.end(), buf.begin(), buf.begin() + 2 * got);
    n += uint64_t(got);
    if (got < want) break;
  }
  std::ofstream o(out, std::ios::binary);
  const auto u32 = [&](uint32_t v) { o.write(reinterpret_cast<const char*>(&v), 4); };
  const auto u16 = [&](uint16_t v) { o.write(reinterpret_cast<const char*>(&v), 2); };
  const uint32_t data = uint32_t(pcm.size() * 2);
  o.write("RIFF", 4); u32(36 + data); o.write("WAVEfmt ", 8); u32(16); u16(1); u16(2); u32(uint32_t(rate));
  u32(uint32_t(rate) * 4); u16(4); u16(16); o.write("data", 4); u32(data);
  o.write(reinterpret_cast<const char*>(pcm.data()), std::streamsize(data));
  return bool(o);
}

}  // namespace jukebox
