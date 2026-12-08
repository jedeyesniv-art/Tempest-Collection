// t2kn_remaster.cpp - see t2kn_remaster.h.
#include "t2kn_remaster.h"

#include <cstdio>

#include "remaster.h"
#include "game_memory.h"
#include "object_scanout.h"

using tempest2000::GameAddress;
using tempest2000::GameMemory;

// The CRY -> RGB table remaster.cpp uses (the emulator's own in t2k.exe): from the native decoder (0x00RRGGBB).
extern "C" uint32_t CRY16ToRGB32[0x10000];
uint32_t CRY16ToRGB32[0x10000];

namespace t2kn_remaster {
namespace {

GameMemory* g_mem = nullptr;   // the memory being captured / published
GameAddress g_program = 0;     // the GPU program being submitted
uint32_t g_site = 0;           // its C++ call site's id

// Reads never throw into remaster (an address no device answers reads 0).
uint8_t R8(uint32_t a) {
  try { return g_mem ? g_mem->read_byte(a & 0xFFFFFF) : 0; } catch (...) { return 0; }
}
uint16_t R16(uint32_t a) {
  try { return g_mem ? g_mem->read_word(a & 0xFFFFFE) : 0; } catch (...) { return 0; }
}
uint32_t R32(uint32_t a) {
  try { return g_mem ? g_mem->read_long(a & 0xFFFFFE) : 0; } catch (...) { return 0; }
}
uint32_t Module() { return g_program; }

// The original caller where remaster needs the exact one (which routines' sprites it takes over, the power-up
// rings' glow, the psycho sphere it leaves alone): set by the C++ (CallerScope), or from the object's draw table
// entry for the rex sprites drawn through shared C++ helpers. Anything else: the C++ site's own id (an identity
// for matching a draw between frames, never a ROM address).
uint32_t Caller() {
  if (!g_mem) return 0;
  if (g_mem->draw_caller) return g_mem->draw_caller;
  constexpr GameAddress kCamel = 0x81CA4A;
  if (g_program == kCamel && R32(0xF03FFC) == 4) {
    switch (g_mem->draw_vex) {
      case 5: return 0x807538;    // draw_pixex
      case 6: return 0x807900;    // draw_mpixex (mpixex)
      case 7: return 0x807344;    // draw_oneup (doneup)
      case 15: return 0x80787C;   // dmpix (dmup)
    }
    if (g_mem->draw_solid == 9) return 0x807538;   // solids' draw_pixex
  }
  return g_site;
}
uint32_t Object() {
  return g_mem && g_mem->draw_object != tempest2000::no_object ? g_mem->draw_object : 0;
}

bool OnSubmit(GameMemory& m, GameAddress program, uint32_t site) {
  g_mem = &m;
  g_program = program;
  g_site = site;
  return remaster::Capture();
}

}  // namespace

void Attach(GameMemory& m) {
  static bool table = false;
  if (!table) {
    for (uint32_t i = 0; i < 0x10000; ++i) {
      const auto c = tempest2000::decode_jaguar_colour(uint16_t(i));
      CRY16ToRGB32[i] = uint32_t(c.red) << 16 | uint32_t(c.green) << 8 | c.blue;
    }
    table = true;
  }
  g_mem = &m;
  remaster::SetBus({R8, R16, R32, Module, Caller, Object, nullptr});
  remaster::SetPictureOfThisFrame(true);
  remaster::SetEnabled(true);
  m.gpu_capture = OnSubmit;
}

void Detach(GameMemory& m) {
  m.gpu_capture = nullptr;
  m.scan_skip = {};
}

bool Attached() { return g_mem && g_mem->gpu_capture == OnSubmit; }

void BeforeScan(GameMemory& m, bool hud_layer) {
  g_mem = &m;
  m.scan_skip = {};
  if (hud_layer) m.scan_skip[0] = {0x50000, 0x50000 + 384 * 2 * 48};   // screen3's HUD rows (we draw them)
  // our scar feedback shows: the play buffers hold stale pictures (their scar was not run)
  if (remaster::FeedbackLately()) m.scan_skip[1] = {0x100000, 0x134800 + 0x34800};
  if (!m.scan_skip[0].second && m.scan_skip[1].second) std::swap(m.scan_skip[0], m.scan_skip[1]);
}

void AfterScan(GameMemory& m) {
  g_mem = &m;
  remaster::AfterFrame(true);
}

bool HudShown(const GameMemory& m) {
  if (m.read_long(0xE374) != 0x80F05E) return false;   // mainloop routine = draw_objects
  const uint16_t type = m.read_word(0xDB7A + 64 + 14);
  return type == 7 || type == 8;
}
int HudRows(const GameMemory& m) { return m.read_word(0xDB7A + 64 + 14) == 7 ? 32 : 48; }
bool Demo(const GameMemory& m) { return m.read_word(0xE9B6) != 0; }

}  // namespace t2kn_remaster
