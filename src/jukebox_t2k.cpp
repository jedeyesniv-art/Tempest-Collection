// jukebox_t2k.cpp - the jukebox's Tempest 2000 tunes: the cartridge's ProTracker modules played by native T2K's own
// tracker and mixer (src/t2k_runtime/game: module_tracker, tracker_voices, audio_mixer), with nothing of the game
// running. The cartridge is booted only as far as its hardware setup (sound RAM, the DSP's sample clock), then
// play_module starts a tune; the 60 Hz music gate advances the tracker as the game's video interrupt does, and the
// mixer turns the DSP's voices into 48 kHz stereo. A module loops for ever: the tune ends with a fade once its song
// position goes back (the end of its order list).
#include "jukebox_sources.h"

#include "audio_mixer.h"
#include "cartridge_boot.h"
#include "cartridge_devices.h"
#include "frame_interrupt.h"
#include "frame_timing.h"
#include "game_memory.h"
#include "jaguar_clocks.h"
#include "module_tracker.h"
#include "tracker_voices.h"

#include <algorithm>
#include <cstring>

namespace jukebox {
namespace {

using namespace tempest2000;

constexpr GameAddress kMusicVolume = 0x80a8;   // the game's music volume byte (frame_interrupt.cpp: volume)
constexpr GameAddress kSongPosition = 0x50be + 3;   // the tracker's position in its order list (module_tracker.cpp)
constexpr double kFadeSeconds = 6.0;
constexpr double kLongest = 9 * 60.0;          // a tune that never goes back ends here (with the fade)

class T2kTune final : public Source {
 public:
  T2kTune(std::shared_ptr<const std::vector<uint8_t>> rom, int index)
      : rom_(std::move(rom)), memory_(std::span<const uint8_t>(*rom_)), devices_(VideoRegion::Ntsc),
        clocks_(VideoRegion::Ntsc), mixer_(kRate) {
    initialize_cartridge_hardware(memory_, devices_);
    memory_.write_byte(kMusicVolume, 255);
    play_module(memory_, devices_, uint16_t(index));
    clocks_.set_serial_divider(27);   // (as initialize_sound sets it: 26.59 MHz / 64 / 28 = 14.8 kHz)
    last_position_ = memory_.read_byte(kSongPosition);
  }
  int Rate() const override { return kRate; }
  int Read(int16_t* out, int frames) override {
    int n = 0;
    while (n < frames) {
      if (at_ < pending_.size()) {
        const StereoSample s = pending_[at_++];
        const double gain = Gain();
        if (gain <= 0) return n;
        out[2 * n] = int16_t(s.left * gain);
        out[2 * n + 1] = int16_t(s.right * gain);
        ++n;
        ++done_;
        continue;
      }
      pending_.clear();
      at_ = 0;
      Step();
    }
    return n;
  }
  double Length() const override { return fade_at_ > 0 ? fade_at_ / double(kRate) + kFadeSeconds : -1; }

 private:
  static constexpr int kRate = 48000;
  // The volume through the closing fade: 1 until the song goes back (or runs too long), then down to 0.
  double Gain() {
    if (fade_at_ == 0 && done_ >= uint64_t(kLongest * kRate)) fade_at_ = done_;
    if (fade_at_ == 0) return 1.0;
    return 1.0 - double(done_ - fade_at_) / (kFadeSeconds * kRate);
  }
  // One Jaguar clock event: a DSP sample (into pending_) or a video refresh (the tracker's 60 Hz gate).
  void Step() {
    const ClockEvent e = clocks_.next_event();
    if (e.serial_sample) {
      mixer_.mix_interval(memory_, clocks_.master_hz(), clocks_.serial_period());
      pending_.insert(pending_.end(), mixer_.samples.begin(), mixer_.samples.end());
    }
    if (e.vertical_blank && advance_frame_music_gate(memory_, {}).requested) {
      advance_module_tracker(memory_);
      publish_tracker_voices(memory_);
      const uint8_t pos = memory_.read_byte(kSongPosition);
      if (pos < last_position_ && fade_at_ == 0) fade_at_ = done_;   // back to an earlier pattern: the song's end
      last_position_ = pos;
    }
  }

  std::shared_ptr<const std::vector<uint8_t>> rom_;
  GameMemory memory_;
  CartridgeDevices devices_;
  JaguarClocks clocks_;
  HostAudioMixer mixer_;
  std::vector<StereoSample> pending_;
  size_t at_ = 0;
  uint64_t done_ = 0, fade_at_ = 0;
  uint8_t last_position_ = 0;
};

}  // namespace

std::unique_ptr<Source> MakeT2kTune(std::shared_ptr<const std::vector<uint8_t>> rom, int index) {
  return std::make_unique<T2kTune>(std::move(rom), index);
}

}  // namespace jukebox
