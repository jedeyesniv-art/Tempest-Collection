// oracle.cpp - checks a ported routine against the emulated one, call by call (see t2k_native.h).
//
// At the routine's entry (a host trap on its first instruction): snapshot main RAM and the registers. The emulator
// runs the real routine. At the instruction after each call site (the return; the stack pointer must be the entry's
// + 4) the port runs on the entry snapshot (reads from it, writes kept aside), then we compare:
//   - registers d0-d7 / a0-a7, and the Z flag where callers branch on it straight after the bsr,
//   - every byte of main RAM: expected = the port's write if it wrote there, else the entry snapshot.
// The stack below the entry's a7 is skipped (the emulated routine's own bsr return addresses).
// Bytes changed during the call by something else (GPU / blitter / DSP / object processor) also show up; outside
// the game's data / bss they are counted as foreign, not as misses. A call the VBL interrupt (Frame) ran inside is
// skipped: Frame changes the game's own variables.
//
// SOUND: the driver call (fox: jsr PLAYFX2) stays emulated. Traps around it record, during the emulated run, the
// registers before / after and the RAM the driver changed; the port's call (External) is checked against the
// recorded one (same registers) and replays its result. So the port runs at the return, not at the entry.
//
// LIVE (--native): the port runs at the entry on the live machine and replaces the routine; a call that needs the
// sound driver (or anything else not ported) is given back to the emulator whole.
#include "t2k_native.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "../traps.h"
#include "t2k_symbols.h"

extern "C" {
extern uint8_t jagMemSpace[];
unsigned int M68KHostGetCCR(void);
void M68KHostSetCCR(unsigned int v);
void M68KHostSetReg(int n, unsigned int v);
}

namespace t2knative {

ExternalCall g_external = nullptr;

namespace {

struct Site { uint32_t addr; uint16_t word; };

struct Routine {
  const char* name;
  Site entry;
  void (*port)(Cpu&, Mem&);
  std::vector<Site> returns;   // the instruction after each bsr / jsr (tools/t2k_symbols.py --callers)
  bool check_z;                // callers branch on Z straight after the call
};

struct SoundCall {
  Cpu before, after;
  std::vector<std::pair<uint32_t, uint8_t>> ram;   // what the driver changed in main RAM
};

struct Pending {
  bool active = false, interrupted = false;
  uint32_t sp = 0;
  Cpu in;
  std::vector<uint8_t> snap;
  std::vector<SoundCall> sounds;
  bool in_sound = false;
  std::vector<uint8_t> sound_snap;
  // replay state, while the port runs
  size_t next_sound = 0;
  std::string sound_why;
};

struct Stats {
  long calls = 0, ok = 0, reg_bad = 0, z_bad = 0, ram_bad = 0, sound_bad = 0, unsupported = 0, lost = 0,
       interrupted = 0, foreign_bytes = 0, sounds = 0;
  int printed = 0;
};

constexpr uint32_t kRam = Mem::kRamEnd;
constexpr Site kPlayFx2Call{0x810EDC, 0x4EB8}, kPlayFx2Ret{0x810EE0, 0x33C0};   // fox: jsr PLAYFX2 / move d0,handl
constexpr Site kFrame{t2ksym::Frame, 0x48E7};                                      // movem.l ...,-(a7)

Routine* g_routine = nullptr;
bool g_live = false;
long g_live_calls = 0, g_live_unsupported = 0;
std::map<uint32_t, long> g_live_unsupported_at;
Pending g_p;
Stats g_s;
std::map<std::string, long> g_cover;
bool g_covering = false;

Cpu ReadCpu() {
  Cpu c;
  for (int i = 0; i < 8; ++i) c.d[i] = traps::Reg(i), c.a[i] = traps::Reg(8 + i);
  c.z = (M68KHostGetCCR() & 4) != 0;
  return c;
}

// ---- live ----------------------------------------------------------------------------------------------------
// Run the port on the live machine, write its results back and skip the emulated routine (an rts runs in its
// place, which pops the return address: a7 is left as at entry). Only Z is set from the port.
bool OnEntryLive() {
  Cpu c = ReadCpu();
  Mem m;
  m.base = m.rom = jagMemSpace;
  g_routine->port(c, m);
  if (m.unsupported) {   // let the emulator do this call
    ++g_live_unsupported;
    ++g_live_unsupported_at[m.unsupported_addr];
    return false;
  }
  ++g_live_calls;
  for (auto& [a, v] : m.writes) jagMemSpace[a] = v;
  for (int i = 0; i < 15; ++i) M68KHostSetReg(i, i < 8 ? c.d[i] : c.a[i - 8]);
  M68KHostSetCCR((M68KHostGetCCR() & ~4u) | (c.z ? 4u : 0u));
  return true;
}

// ---- oracle --------------------------------------------------------------------------------------------------
bool OnEntry() {
  if (g_p.active) ++g_s.lost;   // the previous call never reached a known return
  g_p.active = true;
  g_p.interrupted = false;
  g_p.in = ReadCpu();
  g_p.sp = g_p.in.a[7];
  g_p.snap.assign(jagMemSpace, jagMemSpace + kRam);
  g_p.sounds.clear();
  g_p.in_sound = false;
  return false;   // the emulator runs the real routine
}

bool OnFrame() {
  if (g_p.active) g_p.interrupted = true;
  return false;
}

bool OnSoundCall() {
  if (!g_p.active) return false;
  g_p.sounds.push_back(SoundCall{ReadCpu(), {}, {}});
  g_p.sound_snap.assign(jagMemSpace, jagMemSpace + kRam);
  g_p.in_sound = true;
  return false;
}

bool OnSoundReturn() {
  if (!g_p.active || !g_p.in_sound) return false;
  g_p.in_sound = false;
  SoundCall& s = g_p.sounds.back();
  s.after = ReadCpu();
  // (the Object Processor rewrites its lists while it draws: not the driver's - those bytes are foreign anyway)
  for (uint32_t a = 0; a < kRam; ++a)
    if (jagMemSpace[a] != g_p.sound_snap[a] && !(a >= t2ksym::zerend && a < t2ksym::blist))
      s.ram.emplace_back(a, jagMemSpace[a]);
  return false;
}

// The port's call into the driver, answered from the emulated run's recording.
void ReplaySound(uint32_t addr, Cpu& c, Mem& m) {
  if (addr != t2ksym::PLAYFX2) return m.Unsupported(addr);
  ++g_s.sounds;
  if (g_p.next_sound >= g_p.sounds.size()) {
    g_p.sound_why += " [sound: the port made a call the emulator didn't]";
    return m.Unsupported(addr);
  }
  const SoundCall& s = g_p.sounds[g_p.next_sound++];
  for (int i = 0; i < 15; ++i) {
    const uint32_t want = i < 8 ? s.before.d[i] : s.before.a[i - 8], got = i < 8 ? c.d[i] : c.a[i - 8];
    if (want != got) {
      char b[80];
      std::snprintf(b, sizeof b, " [sound call %zu: %c%d emu %08X port %08X]", g_p.next_sound, i < 8 ? 'd' : 'a',
                    i & 7, want, got);
      g_p.sound_why += b;
    }
  }
  for (int i = 0; i < 8; ++i) c.d[i] = s.after.d[i];
  for (int i = 0; i < 7; ++i) c.a[i] = s.after.a[i];
  for (auto& [a, v] : s.ram) m.w8(a, v);
}

const char* Region(uint32_t a) {
  // the Object Processor's lists (zerend .. blist: list1, list2 and their padding): the display hardware writes
  // back into them while it draws, so they change under any routine (seen: list1+31 / +36 during collie)
  if (a >= t2ksym::zerend && a < t2ksym::blist) return "OP list";
  if (a >= t2ksym::USERRAM && a < 0x18D2A) return "data/bss";
  return "other";
}

bool OnReturn() {
  if (!g_p.active) return false;
  const Cpu now = ReadCpu();
  if (now.a[7] != g_p.sp + 4) return false;   // not our return (another path through this instruction)
  g_p.active = false;
  ++g_s.calls;
  if (g_p.interrupted) { ++g_s.interrupted; return false; }

  // run the port on the entry state
  Cpu out = g_p.in;
  Mem mem;
  mem.base = g_p.snap.data();
  mem.rom = jagMemSpace;
  g_p.next_sound = 0;
  g_p.sound_why.clear();
  g_external = ReplaySound;
  g_covering = true;
  g_routine->port(out, mem);
  g_covering = false;
  g_external = nullptr;
  out.a[7] += 4;   // the rts
  if (mem.unsupported && g_p.sound_why.empty()) {
    ++g_s.unsupported;
    if (g_s.printed++ < 20)
      std::fprintf(stderr, "oracle %s: call %ld unsupported at $%06X\n", g_routine->name, g_s.calls,
                   mem.unsupported_addr);
    return false;
  }
  std::string why = g_p.sound_why;
  if (g_p.next_sound != g_p.sounds.size()) {
    char b[80];
    std::snprintf(b, sizeof b, " [sound: port made %zu calls, emulator %zu]", g_p.next_sound, g_p.sounds.size());
    why += b;
  }
  const bool sound_bad = !why.empty();
  std::string regs;
  for (int i = 0; i < 16; ++i) {
    const uint32_t want = i < 8 ? out.d[i] : out.a[i - 8], got = i < 8 ? now.d[i] : now.a[i - 8];
    if (want != got) {
      char b[64];
      std::snprintf(b, sizeof b, " %c%d port %08X emu %08X", i < 8 ? 'd' : 'a', i & 7, want, got);
      regs += b;
    }
  }
  why += regs;
  const bool reg_bad = !regs.empty();
  const bool z_bad = g_routine->check_z && now.z != out.z;
  if (z_bad) why += now.z ? " Z: emu set, port clear" : " Z: emu clear, port set";
  long ram_bad = 0;
  const uint32_t stack_lo = g_p.sp >= 256 ? g_p.sp - 256 : 0;
  for (uint32_t a = 0; a < kRam; ++a) {
    if (a >= stack_lo && a < g_p.sp) continue;
    auto it = mem.writes.find(a);
    const uint8_t want = it != mem.writes.end() ? it->second : g_p.snap[a];
    if (jagMemSpace[a] == want) continue;
    if (it == mem.writes.end() && std::strcmp(Region(a), "data/bss") != 0) { ++g_s.foreign_bytes; continue; }
    if (ram_bad++ < 4) {
      char b[96];
      std::snprintf(b, sizeof b, " [$%06X %s: was %02X port %02X emu %02X]", a, Region(a), g_p.snap[a], want,
                    jagMemSpace[a]);
      why += b;
    }
  }
  if (sound_bad) ++g_s.sound_bad;
  if (reg_bad) ++g_s.reg_bad;
  if (z_bad) ++g_s.z_bad;
  if (ram_bad) ++g_s.ram_bad;
  if (!sound_bad && !reg_bad && !z_bad && !ram_bad) ++g_s.ok;
  else if (g_s.printed++ < 20)
    std::fprintf(stderr, "oracle %s: call %ld MISMATCH (a6 %06X, %zu bytes written by the port)%s\n",
                 g_routine->name, g_s.calls, g_p.in.a[6], mem.writes.size(), why.c_str());
  return false;
}

std::vector<Routine>& Routines() {
  static std::vector<Routine> r = {
      // collie: entry word tst _sz; returns from tools/t2k_symbols.py --callers collie (address, ROM word there)
      {"collie", {t2ksym::collie, 0x4A79}, collie,
       {{0x80A1D2, 0x6700}, {0x80A2B8, 0x6700}, {0x80AC9E, 0x6600}, {0x80ACAC, 0x6600}, {0x80ACBA, 0x6600},
        {0x80AEE4, 0x6600}, {0x80AF12, 0x6600}, {0x80AFD8, 0x6600}, {0x80B14C, 0x6682}, {0x80B55C, 0x6600},
        {0x80BA80, 0x6600}, {0x80BD8E, 0x6600}, {0x80BEF0, 0x6600}, {0x80C088, 0x6600}, {0x80C1C0, 0x6600}},
       true},
      // run_flipper: called through run_vex by run_objects' jsr (a0); it returns to hack (movem.l (a7)+,d6-d7),
      // which sets no flags and is followed by move.l (a7)+,a6: nobody reads Z.
      {"run_flipper", {t2ksym::run_flipper, 0x4A79}, run_flipper, {{t2ksym::hack, 0x4CDF}}, false},
  };
  return r;
}

}  // namespace

void Cover(const char* name) {
  if (g_covering) ++g_cover[name];
}

bool InstallNative(const char* spec) {
  g_live = true;
  return InstallOracle(spec);
}

bool InstallOracle(const char* spec) {
  for (Routine& r : Routines())
    if (r.name == std::string(spec)) g_routine = &r;
  if (!g_routine) {
    std::fprintf(stderr, "oracle: unknown routine %s (have: collie, run_flipper)\n", spec);
    return false;
  }
  bool ok = traps::Install(g_routine->entry.addr, g_routine->entry.word, g_live ? OnEntryLive : OnEntry);
  if (!g_live) {
    for (const Site& s : g_routine->returns) ok &= traps::Install(s.addr, s.word, OnReturn);
    ok &= traps::Install(kPlayFx2Call.addr, kPlayFx2Call.word, OnSoundCall);
    ok &= traps::Install(kPlayFx2Ret.addr, kPlayFx2Ret.word, OnSoundReturn);
    ok &= traps::Install(kFrame.addr, kFrame.word, OnFrame);
  }
  std::fprintf(stderr, "%s: %s at $%06X%s\n", g_live ? "native" : "oracle", spec, g_routine->entry.addr,
               ok ? "" : " - INSTALL FAILED");
  return ok;
}

void OracleReport() {
  if (!g_routine) return;
  if (g_live) {
    std::fprintf(stderr, "native %s: %ld calls run by the port, %ld left to the emulator (unsupported)\n",
                 g_routine->name, g_live_calls, g_live_unsupported);
    for (auto& [a, n] : g_live_unsupported_at) std::fprintf(stderr, "  unsupported at $%06X: %ld\n", a, n);
    return;
  }
  std::fprintf(stderr,
               "oracle %s: %ld calls, %ld identical; mismatches: registers %ld, Z %ld, RAM %ld, sound %ld; "
               "unsupported %ld; interrupted by the VBL %ld; lost %ld; foreign RAM bytes %ld; sound calls "
               "replayed %ld\n",
               g_routine->name, g_s.calls, g_s.ok, g_s.reg_bad, g_s.z_bad, g_s.ram_bad, g_s.sound_bad,
               g_s.unsupported, g_s.interrupted, g_s.lost, g_s.foreign_bytes, g_s.sounds);
  for (auto& [name, n] : g_cover) std::fprintf(stderr, "  ran %-26s %ld\n", name.c_str(), n);
}

}  // namespace t2knative
