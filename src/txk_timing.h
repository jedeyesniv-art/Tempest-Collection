// txk_timing.h - TxK's timings in its log (userdata\logs\txk.log), for the Steam Deck's slowdown in busy levels
// (2026-12-25): every 600 ticks a few "timing" lines - the game's own frames, our tick, GPU and CPU time a thread, and
// the worst ticks. The counting is a few numbers a tick; the slow parts (thread list, sysfs, the log) run on their own
// thread. Setting txk_timing = 0 turns it off.
#pragma once

#include <cstdint>

namespace txk_timing {

struct Tick {
  int play = 0;             // frames the game finished since the last tick (its play counter's steps: 0, 1 or 2)
  int catch_up = 0;         // 0 = the first tick for this picture; more = run to catch up (we were late)
  float run_ms = 0;         // the core's retro_run: waiting for the game + handing its draws to the GPU
  float gpu_ms = -1;        // GPU time from the first to the last of a recent tick's draws (-1 = not known yet)
  float present_ms = 0;     // the last picture's copy, draw and wait for the display
};

void Start();               // from the main thread (it is named in the log)
void Add(const Tick& t);    // each tick, from the main thread
void Pause();               // our menu is open: the second being counted is dropped
void Stop();

}  // namespace txk_timing
