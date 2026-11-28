// t2k_native.h - Tempest 2000's 68K routines ported to C++ (a feasibility study for a native T2K, by Frogacuda's
// method from native T3K: same memory layout, port function by function, prove each one against the emulator).
// NOTES.md "Native T2K study" has the findings.
#pragma once
#include "jag_mem.h"

namespace t2knative {

// Ported routines: the CPU registers in and out, memory through Mem. Same register / flag effects as the 68K.
void collie(Cpu& c, Mem& m);        // yak.s collie, $80C604 (collie.cpp)
void run_flipper(Cpu& c, Mem& m);   // yak.s run_flipper, $80AE56: a Flipper's whole update (flipper.cpp)

// Shared between ports (collie.cpp).
void rannum(Cpu& c, Mem& m);        // $8100D2
void zappit(Cpu& c, Mem& m);        // the Superzapper kills the object in a6
void colok1(Cpu& c, Mem& m);        // the bullet loop; d6 = 0 kills the bullet, d6 != 0 only finds it (mcollie)

// A call out of ported code into 68K code that stays emulated (the Imagitec sound driver: fox -> PLAYFX2). The
// oracle answers it from what the emulated run did (it replays the call's registers and RAM writes, and checks the
// port called it with the same registers); with no handler (live mode) the call marks the run unsupported, so the
// emulator does the whole routine instead.
using ExternalCall = void (*)(uint32_t addr, Cpu& c, Mem& m);
extern ExternalCall g_external;
inline void External(uint32_t addr, Cpu& c, Mem& m) {
  if (g_external) g_external(addr, c, m);
  else m.Unsupported(addr);
}

// Coverage: each ported routine counts its runs (in the oracle), so a test shows which paths it reached.
void Cover(const char* name);

// The oracle: t2k.exe --oracle=<routine> runs the port beside the emulated routine on every call and compares
// registers, the Z flag and all of main RAM at the return. Prints a summary at exit.
bool InstallOracle(const char* spec);
// --native=<routine>: the port REPLACES the emulated routine (live; with --ramhash to compare whole runs).
bool InstallNative(const char* spec);
void OracleReport();

}  // namespace t2knative
