// jukebox_sources.cpp - see jukebox_sources.h: Ogg Vorbis (stb_vorbis), raw big-endian PCM and ATRAC9 (LibAtrac9).
#include "jukebox_sources.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>

#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"   // (src/t3k_runtime; its code is compiled once, as its own C file)
#include "libatrac9.h"    // (third_party/LibAtrac9, MIT)

namespace fs = std::filesystem;

namespace jukebox {
namespace {

// A file's name as UTF-8 (path::string() throws on Windows for a name its code page can't hold).
std::string Utf8Name(const fs::path& p) {
  const std::u8string u = p.filename().u8string();
  return std::string(u.begin(), u.end());
}

bool ReadRange(const fs::path& file, uint64_t offset, uint64_t size, std::vector<uint8_t>* out) {
  std::ifstream f(file, std::ios::binary);
  if (!f) return false;
  f.seekg(std::streamoff(offset));
  out->resize(size_t(size));
  f.read(reinterpret_cast<char*>(out->data()), std::streamsize(size));
  return uint64_t(f.gcount()) == size;
}

uint32_t Le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
uint16_t Le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

class Vorbis final : public Source {
 public:
  explicit Vorbis(std::vector<uint8_t> data) : data_(std::move(data)) {
    int error = 0;
    v_ = stb_vorbis_open_memory(data_.data(), int(data_.size()), &error, nullptr);
    if (v_) {
      const stb_vorbis_info info = stb_vorbis_get_info(v_);
      rate_ = int(info.sample_rate);
      channels_ = info.channels;
      length_ = stb_vorbis_stream_length_in_seconds(v_);
    }
  }
  ~Vorbis() override {
    if (v_) stb_vorbis_close(v_);
  }
  bool ok() const { return v_ && (channels_ == 1 || channels_ == 2); }
  int Rate() const override { return rate_; }
  int Read(int16_t* lr, int frames) override {
    int n = 0;
    while (n < frames) {
      const int got = stb_vorbis_get_samples_short_interleaved(v_, 2, lr + 2 * n, 2 * (frames - n));
      if (got <= 0) break;
      n += got;
    }
    return n;
  }
  double Length() const override { return length_; }

 private:
  std::vector<uint8_t> data_;
  stb_vorbis* v_ = nullptr;
  int rate_ = 0, channels_ = 0;
  double length_ = -1;
};

class RawBe final : public Source {
 public:
  RawBe(const fs::path& file, uint64_t offset, uint64_t size, int rate)
      : f_(file, std::ios::binary), left_(size / 4), rate_(rate), length_(double(size / 4) / rate) {
    f_.seekg(std::streamoff(offset));
  }
  bool ok() const { return bool(f_); }
  int Rate() const override { return rate_; }
  int Read(int16_t* lr, int frames) override {
    const int n = int(std::min<uint64_t>(uint64_t(frames), left_));
    buf_.resize(size_t(n) * 4);
    f_.read(reinterpret_cast<char*>(buf_.data()), std::streamsize(buf_.size()));
    const int got = int(f_.gcount() / 4);
    for (int i = 0; i < 2 * got; ++i) lr[i] = int16_t(buf_[2 * i] << 8 | buf_[2 * i + 1]);
    left_ -= uint64_t(got);
    return got;
  }
  double Length() const override { return length_; }

 private:
  std::ifstream f_;
  std::vector<uint8_t> buf_;
  uint64_t left_;
  int rate_;
  double length_;
};

// ATRAC9 in RIFF (WAVE_FORMAT_EXTENSIBLE): the codec's 4 config bytes at 'fmt ' + 44; 'fact': the sample count and
// the encoder's delay (skipped); 'data': superframes of superframeSize bytes, framesInSuperframe frames each. A frame
// the decoder refuses (TxK's TranceOne has one, NOTES.md) plays as silence.
class At9 final : public Source {
 public:
  explicit At9(std::vector<uint8_t> file) : file_(std::move(file)) {
    const uint8_t* p = file_.data();
    if (file_.size() < 12 || std::memcmp(p, "RIFF", 4) != 0 || std::memcmp(p + 8, "WAVE", 4) != 0) return;
    const uint8_t* config = nullptr;
    uint32_t samples = 0, delay = 0;
    for (size_t at = 12; at + 8 <= file_.size();) {
      const uint32_t size = Le32(p + at + 4);
      const uint8_t* body = p + at + 8;
      if (at + 8 + size > file_.size()) break;
      if (std::memcmp(p + at, "fmt ", 4) == 0 && size >= 48) {
        config = body + 44;
        channels_ = Le16(body + 2);
      } else if (std::memcmp(p + at, "fact", 4) == 0 && size >= 12) {
        samples = Le32(body);
        delay = Le32(body + 8);
      } else if (std::memcmp(p + at, "data", 4) == 0) {
        data_ = body;
        data_size_ = size;
      }
      at += 8 + size + (size & 1);
    }
    if (!config || !data_ || channels_ < 1 || channels_ > 2) return;
    h_ = Atrac9GetHandle();
    if (Atrac9InitDecoder(h_, const_cast<unsigned char*>(config)) != 0) return;
    Atrac9GetCodecInfo(h_, &info_);
    frame_.resize(size_t(info_.frameSamples) * size_t(info_.channels));
    skip_ = delay;
    left_ = samples ? samples : UINT64_MAX;
    ok_ = info_.superframeSize > 0 && info_.framesInSuperframe > 0 && info_.channels == channels_;
    if (ok_ && samples) length_ = double(samples) / info_.samplingRate;
  }
  ~At9() override {
    if (h_) Atrac9ReleaseHandle(h_);
  }
  bool ok() const { return ok_; }
  int Rate() const override { return info_.samplingRate; }
  int Read(int16_t* lr, int frames) override {
    int n = 0;
    while (n < frames && left_ > 0) {
      if (have_ == used_ && !Decode()) break;
      const int take = int(std::min<uint64_t>({uint64_t(frames - n), uint64_t(have_ - used_), left_}));
      for (int i = 0; i < take; ++i) {
        const int16_t* s = &frame_[size_t(used_ + i) * size_t(channels_)];
        lr[2 * (n + i)] = s[0];
        lr[2 * (n + i) + 1] = s[channels_ - 1];
      }
      n += take;
      used_ += take;
      left_ -= uint64_t(take);
    }
    return n;
  }
  double Length() const override { return length_; }

 private:
  // The next frame into frame_ (the encoder's delay dropped); false at the end of the data.
  bool Decode() {
    for (;;) {
      const uint64_t super_at = uint64_t(super_) * uint64_t(info_.superframeSize);
      if (super_at + uint64_t(info_.superframeSize) > data_size_) return false;
      if (in_super_ == 0) pos_ = super_at;
      int used = 0;
      if (Atrac9Decode(h_, data_ + pos_, frame_.data(), &used) != 0 || used <= 0) {
        std::fill(frame_.begin(), frame_.end(), int16_t(0));
        used = 0;
      }
      pos_ += uint64_t(used);
      if (++in_super_ >= info_.framesInSuperframe) {
        in_super_ = 0;
        ++super_;
      }
      have_ = info_.frameSamples;
      used_ = 0;
      if (skip_ >= uint64_t(have_)) {   // all of this frame is the encoder's delay
        skip_ -= uint64_t(have_);
        continue;
      }
      used_ = int(skip_);
      skip_ = 0;
      return true;
    }
  }

  std::vector<uint8_t> file_;
  const uint8_t* data_ = nullptr;
  uint64_t data_size_ = 0, pos_ = 0, skip_ = 0, left_ = 0;
  double length_ = -1;
  int channels_ = 0, super_ = 0, in_super_ = 0, have_ = 0, used_ = 0;
  void* h_ = nullptr;
  Atrac9CodecInfo info_{};
  std::vector<int16_t> frame_;
  bool ok_ = false;
};

}  // namespace

std::unique_ptr<Source> MakeVorbis(const fs::path& file, uint64_t offset, uint64_t size, std::string* err) {
  std::vector<uint8_t> data;
  if (!ReadRange(file, offset, size, &data)) {
    if (err) *err = "can't read " + Utf8Name(file);
    return nullptr;
  }
  auto v = std::make_unique<Vorbis>(std::move(data));
  if (!v->ok()) {
    if (err) *err = "not an Ogg Vorbis stream";
    return nullptr;
  }
  return v;
}

std::unique_ptr<Source> MakeRawBe(const fs::path& file, uint64_t offset, uint64_t size, int rate, std::string* err) {
  auto r = std::make_unique<RawBe>(file, offset, size, rate);
  if (!r->ok()) {
    if (err) *err = "can't read " + Utf8Name(file);
    return nullptr;
  }
  return r;
}

std::unique_ptr<Source> MakeAt9(const fs::path& file, std::string* err) {
  std::error_code ec;
  const uint64_t size = fs::file_size(file, ec);
  std::vector<uint8_t> data;
  if (ec || !ReadRange(file, 0, size, &data)) {
    if (err) *err = "can't read " + Utf8Name(file);
    return nullptr;
  }
  auto a = std::make_unique<At9>(std::move(data));
  if (!a->ok()) {
    if (err) *err = Utf8Name(file) + " is not a decrypted ATRAC9 file";
    return nullptr;
  }
  return a;
}

}  // namespace jukebox
