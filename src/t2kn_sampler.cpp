// t2kn_sampler.cpp - a small sampling profiler for native T2K's test runs (T2KN_SAMPLE=from:to, seconds since the
// program started): a thread stops the main thread every millisecond inside that window, walks its stack and, at
// the end, prints the functions most often on it (inclusive: each function once per sample) with their share.
// Windows only; names need the .pdb beside the exe (cmake: t2k_native is built with debug information).
#include "t2kn_sampler.h"

#include <SDL3/SDL_timer.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <timeapi.h>
#include <dbghelp.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "dbghelp.lib")

namespace t2kn_sampler {
namespace {
std::thread g_thread;
std::atomic<bool> g_stop{false};
std::vector<std::vector<DWORD64>> g_samples;
std::vector<ULONGLONG> g_sample_at;   // when (QueryPerformanceCounter)
std::vector<ULONGLONG> g_marks;       // pictures presented (Mark)
ULONGLONG Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return ULONGLONG(t.QuadPart); }
ULONGLONG g_from = 0, g_to = ~0ull;   // the window, in QueryPerformanceCounter ticks

void Run(HANDLE target, double from, double to) {
  // the window in SDL's clock (the frame log's: T2KN_FRAMETIMES "at S s")
  timeBeginPeriod(1);
  while (!g_stop) {
    const double t = double(SDL_GetTicksNS()) / 1e9;
    if (t > to) break;
    if (t >= from && SuspendThread(target) != DWORD(-1)) {
      CONTEXT c{};
      c.ContextFlags = CONTEXT_FULL;
      std::vector<DWORD64> stack;
      if (GetThreadContext(target, &c)) {
        STACKFRAME64 f{};
        f.AddrPC.Offset = c.Rip, f.AddrPC.Mode = AddrModeFlat;
        f.AddrFrame.Offset = c.Rbp, f.AddrFrame.Mode = AddrModeFlat;
        f.AddrStack.Offset = c.Rsp, f.AddrStack.Mode = AddrModeFlat;
        for (int i = 0; i < 48; ++i) {
          if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, GetCurrentProcess(), target, &f, &c, nullptr,
                           SymFunctionTableAccess64, SymGetModuleBase64, nullptr) || !f.AddrPC.Offset)
            break;
          stack.push_back(f.AddrPC.Offset);
        }
      }
      ResumeThread(target);
      if (!stack.empty()) g_samples.push_back(std::move(stack)), g_sample_at.push_back(Now());
    }
    Sleep(1);
  }
  timeEndPeriod(1);
}

std::string Name(DWORD64 address) {
  alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 256]{};
  auto* s = reinterpret_cast<SYMBOL_INFO*>(buffer);
  s->SizeOfStruct = sizeof(SYMBOL_INFO);
  s->MaxNameLen = 255;
  DWORD64 offset = 0;
  if (SymFromAddr(GetCurrentProcess(), address, &offset, s)) return s->Name;
  char hex[32];
  std::snprintf(hex, sizeof hex, "?%llx", (unsigned long long)address);
  return hex;
}
}  // namespace

void Start() {
  const char* spec = std::getenv("T2KN_SAMPLE");
  if (!spec) return;
  double from = std::atof(spec), to = from + 1;
  if (const char* colon = std::strchr(spec, ':')) to = std::atof(colon + 1);
  SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
  SymInitialize(GetCurrentProcess(), nullptr, TRUE);
  HANDLE self = nullptr;
  DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self, 0, FALSE, DUPLICATE_SAME_ACCESS);
  LARGE_INTEGER hz;
  QueryPerformanceFrequency(&hz);
  const double now = double(SDL_GetTicksNS()) / 1e9;
  g_from = Now() + ULONGLONG(std::max(0.0, from - now) * double(hz.QuadPart));
  g_to = Now() + ULONGLONG(std::max(0.0, to - now) * double(hz.QuadPart));
  g_thread = std::thread(Run, self, from, to);
}

void Mark() {
  const ULONGLONG t = Now();
  if (g_thread.joinable() && t >= g_from && t <= g_to) g_marks.push_back(t);
}

void Report() {
  if (!g_thread.joinable()) return;
  g_stop = true;
  g_thread.join();
  std::fprintf(stderr, "sampler: %zu pictures, %zu samples in the window\n", g_marks.size(), g_samples.size());
  // only the samples inside the longest gap between two pictures (the stall), when pictures were marked
  if (g_marks.size() >= 2) {
    size_t best = 1;
    for (size_t i = 1; i < g_marks.size(); ++i)
      if (g_marks[i] - g_marks[i - 1] > g_marks[best] - g_marks[best - 1]) best = i;
    LARGE_INTEGER hz;
    QueryPerformanceFrequency(&hz);
    const ULONGLONG a = g_marks[best - 1], b = g_marks[best];
    std::vector<std::vector<DWORD64>> kept;
    for (size_t i = 0; i < g_samples.size(); ++i)
      if (g_sample_at[i] >= a && g_sample_at[i] <= b) kept.push_back(std::move(g_samples[i]));
    std::fprintf(stderr, "sampler: the longest gap between pictures: %.1f ms\n", double(b - a) * 1000.0 / double(hz.QuadPart));
    g_samples.swap(kept);
  }
  std::map<std::string, unsigned> inclusive, leaf;
  for (const auto& stack : g_samples) {
    std::set<std::string> seen;
    for (size_t i = 0; i < stack.size(); ++i) {
      const std::string n = Name(stack[i]);
      if (i == 0) ++leaf[n];
      if (seen.insert(n).second) ++inclusive[n];
    }
  }
  const double total = double(std::max<size_t>(g_samples.size(), 1));
  auto print = [&](const char* title, const std::map<std::string, unsigned>& m, size_t n) {
    std::vector<std::pair<unsigned, std::string>> v;
    for (auto& [name, count] : m) v.push_back({count, name});
    std::sort(v.rbegin(), v.rend());
    std::fprintf(stderr, "sampler: %s (%zu samples)\n", title, g_samples.size());
    for (size_t i = 0; i < std::min(n, v.size()); ++i)
      std::fprintf(stderr, "sampler: %5.1f%%  %s\n", 100.0 * v[i].first / total, v[i].second.c_str());
  };
  print("inclusive", inclusive, 40);
  print("leaf", leaf, 15);
  SymCleanup(GetCurrentProcess());
}
}  // namespace t2kn_sampler

#else
namespace t2kn_sampler {
void Start() {}
void Report() {}
}  // namespace t2kn_sampler
#endif
