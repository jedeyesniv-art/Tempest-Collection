// jukebox_sources.h - the jukebox's decoders: each track is a Source of 16-bit stereo at its own rate.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace jukebox {

class Source {
 public:
  virtual ~Source() = default;
  virtual int Rate() const = 0;                   // frames a second
  virtual int Read(int16_t* lr, int frames) = 0;  // interleaved stereo; fewer than asked (0) = the end
  virtual double Length() const { return -1; }    // seconds; -1 = not known (yet)
};

// Tempest 2000: module `index` of the cartridge (jukebox_t2k.cpp).
std::unique_ptr<Source> MakeT2kTune(std::shared_ptr<const std::vector<uint8_t>> rom, int index);
// Tempest 3000: an Ogg Vorbis stream (a .nuz segment) at offset / size in file.
std::unique_ptr<Source> MakeVorbis(const std::filesystem::path& file, uint64_t offset, uint64_t size, std::string* err);
// Tempest 3000: an .iso's raw music, 16-bit big-endian stereo at 32 kHz, at offset / size in file.
std::unique_ptr<Source> MakeRawBe(const std::filesystem::path& file, uint64_t offset, uint64_t size, int rate,
                                  std::string* err);
// TxK: an ATRAC9 .at9 file (RIFF), decrypted.
std::unique_ptr<Source> MakeAt9(const std::filesystem::path& file, std::string* err);

}  // namespace jukebox
