// txk_timing.cpp - see txk_timing.h.
#include "txk_timing.h"

#ifndef _WIN32
// (MACOS.md) the Windows / Proton thread and sysfs readings: not on the Mac yet, where the timing lines are not written
namespace txk_timing {
void Start() {}
void Add(const Tick&) {}
void Pause() {}
void Stop() {}
}  // namespace txk_timing
#else
#include <windows.h>
#include <tlhelp32.h>
#undef min
#undef max

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace txk_timing {
namespace {

constexpr size_t kTicks = 600;    // a report
constexpr int kSecond = 60;

std::thread g_thread;
std::mutex g_mutex;
std::condition_variable g_wake;
bool g_quit = false;
std::vector<Tick> g_ready;        // a full report's ticks, for the thread
std::vector<Tick> g_ticks;        // main thread only
int g_second = 0, g_second_frames = 0, g_slowest = -1;   // main thread only: the game's frames in each 60 ticks of play
int g_ready_slowest = -1;
uint64_t g_first_tick = 0, g_ready_first = 0;
DWORD g_main = 0;

// Each thread's CPU time so far, ms.
struct Cpu { double ms; std::string name; };
std::map<DWORD, Cpu> Threads() {
  std::map<DWORD, Cpu> out;
  const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snap == INVALID_HANDLE_VALUE) return out;
  using GetDescription = HRESULT(WINAPI*)(HANDLE, PWSTR*);   // (not in every Wine: looked up)
  static const auto describe = reinterpret_cast<GetDescription>(
      reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "GetThreadDescription")));
  THREADENTRY32 te{};
  te.dwSize = sizeof te;
  for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
    if (te.th32OwnerProcessID != GetCurrentProcessId()) continue;
    const HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
    if (!h) continue;
    FILETIME c, e, k, u;
    if (GetThreadTimes(h, &c, &e, &k, &u)) {
      auto ms = [](FILETIME t) { return double(uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) / 1e4; };
      std::string name = te.th32ThreadID == g_main ? "main" : "";
      PWSTR w = nullptr;
      if (name.empty() && describe && SUCCEEDED(describe(h, &w)) && w) {
        for (const wchar_t* p = w; *p; ++p) name += *p < 128 ? char(*p) : '?';
        LocalFree(w);
      }
      if (name.empty()) name = "#" + std::to_string(te.th32ThreadID);
      if (name == "PCSB00494") name = "game";
      out[te.th32ThreadID] = {ms(k) + ms(u), name};
    }
    CloseHandle(h);
  }
  CloseHandle(snap);
  return out;
}

// A number in a Linux file (under Proton, Z: is /); -1 = none (Windows).
double SysNumber(const char* path) {
  FILE* f = std::fopen(path, "r");
  if (!f) return -1;
  double v = -1;
  if (std::fscanf(f, "%lf", &v) != 1) v = -1;
  std::fclose(f);
  return v;
}

struct Mean {
  double sum = 0, top = 0;
  int n = 0;
  void Add(double v) { if (v >= 0) { sum += v; top = std::max(top, v); ++n; } }
  double Get() const { return n ? sum / n : -1; }
};

std::string Spread(std::vector<float> v) {   // mean / 95% / most
  if (v.empty()) return "?";
  std::sort(v.begin(), v.end());
  double sum = 0;
  for (float x : v) sum += x;
  char b[64];
  std::snprintf(b, sizeof b, "%.1f/%.1f/%.1f", sum / double(v.size()), v[size_t(double(v.size() - 1) * 0.95)], v.back());
  return b;
}

void Report(const std::vector<Tick>& t, int slowest, uint64_t first, const std::map<DWORD, Cpu>& a,
            const std::map<DWORD, Cpu>& b, double wall_ms, const Mean& busy, const Mean& gpu_mhz, const Mean& cpu_mhz) {
  int play = 0, late = 0;
  std::vector<float> run, gpu, present;
  for (const Tick& x : t) {
    play += x.play;
    late += x.catch_up > 0;
    run.push_back(x.run_ms);
    if (x.gpu_ms >= 0) gpu.push_back(x.gpu_ms);
    if (!x.catch_up) present.push_back(x.present_ms);
  }
  char slow[48] = "";
  if (slowest >= 0) std::snprintf(slow, sizeof slow, " (slowest second %d of 60)", slowest);
  std::string s = "timing: game frames " + std::to_string(play) + " of " + std::to_string(t.size()) + slow + ", caught up " +
                  std::to_string(late) + "; ms mean/95%/most: run " + Spread(run) + ", gpu " + Spread(gpu) + ", present " +
                  Spread(present) + "\n";
  // CPU: ms a tick, so 16.7 = a whole core.
  std::vector<std::pair<double, std::string>> cpu;
  double all = 0;
  for (const auto& [id, c] : b) {
    const auto old = a.find(id);
    const double ms = (c.ms - (old == a.end() ? 0 : old->second.ms)) / std::max(1.0, wall_ms) * (1000.0 / 60);
    all += ms;
    cpu.push_back({ms, c.name});
  }
  std::sort(cpu.rbegin(), cpu.rend());
  char x[128];
  std::snprintf(x, sizeof x, "timing: cpu ms a tick: all %.1f", all);
  s += x;
  for (size_t i = 0; i < cpu.size() && i < 6 && cpu[i].first >= 0.05; ++i) {
    std::snprintf(x, sizeof x, ", %.40s %.1f", cpu[i].second.c_str(), cpu[i].first);
    s += x;
  }
  if (busy.n) {
    std::snprintf(x, sizeof x, "; gpu busy %.0f%% (most %.0f%%)", busy.Get(), busy.top);
    s += x;
  }
  if (gpu_mhz.n) { std::snprintf(x, sizeof x, ", gpu %.0f MHz", gpu_mhz.Get()); s += x; }
  if (cpu_mhz.n) { std::snprintf(x, sizeof x, ", fastest core %.0f MHz", cpu_mhz.Get()); s += x; }
  s += "\ntiming: worst ticks:";
  std::vector<size_t> order(t.size());
  for (size_t i = 0; i < order.size(); ++i) order[i] = i;
  const size_t worst = std::min<size_t>(4, order.size());
  std::partial_sort(order.begin(), order.begin() + worst, order.end(), [&](size_t p, size_t q) { return t[p].run_ms > t[q].run_ms; });
  for (size_t i = 0; i < worst; ++i) {
    const Tick& w = t[order[i]];
    std::snprintf(x, sizeof x, "%s %llu run %.1f gpu %.1f present %.1f", i ? ";" : "", (unsigned long long)(first + order[i]),
                  w.run_ms, w.gpu_ms, w.present_ms);
    s += x;
  }
  std::fprintf(stderr, "%s\n", s.c_str());
}

void Loop() {
  std::map<DWORD, Cpu> before = Threads();
  auto since = std::chrono::steady_clock::now();
  Mean busy, gpu_mhz, cpu_mhz;
  // The GPU's card: card0 or card1, whichever has the number.
  std::string card;
  for (const char* c : {"Z:/sys/class/drm/card0/device/", "Z:/sys/class/drm/card1/device/"})
    if (card.empty() && SysNumber((std::string(c) + "gpu_busy_percent").c_str()) >= 0) card = c;
  std::string clock;
  for (int i = 0; i < 12 && !card.empty() && clock.empty(); ++i) {
    const std::string p = card + "hwmon/hwmon" + std::to_string(i) + "/freq1_input";
    if (SysNumber(p.c_str()) >= 0) clock = p;
  }
  for (;;) {
    std::vector<Tick> t;
    int slowest;
    uint64_t first;
    {
      std::unique_lock lock(g_mutex);
      g_wake.wait_for(lock, std::chrono::milliseconds(250), [] { return g_quit || !g_ready.empty(); });
      if (g_quit) return;
      t.swap(g_ready);
      slowest = g_ready_slowest;
      first = g_ready_first;
    }
    if (!card.empty()) {
      busy.Add(SysNumber((card + "gpu_busy_percent").c_str()));
      if (!clock.empty()) gpu_mhz.Add(SysNumber(clock.c_str()) / 1e6);
      double top = -1;
      for (int i = 0; i < 8; ++i)
        top = std::max(top, SysNumber(("Z:/sys/devices/system/cpu/cpu" + std::to_string(i) + "/cpufreq/scaling_cur_freq").c_str()));
      if (top > 0) cpu_mhz.Add(top / 1000);
    }
    if (t.empty()) continue;
    const auto now = std::chrono::steady_clock::now();
    std::map<DWORD, Cpu> after = Threads();
    Report(t, slowest, first, before, after, std::chrono::duration<double, std::milli>(now - since).count(), busy, gpu_mhz, cpu_mhz);
    before = std::move(after);
    since = now;
    busy = gpu_mhz = cpu_mhz = {};
  }
}

}  // namespace

void Start() {
  if (g_thread.joinable()) return;
  g_main = GetCurrentThreadId();
  g_ticks.reserve(kTicks);
  g_thread = std::thread(Loop);
}

void Add(const Tick& t) {
  if (!g_thread.joinable()) return;
  g_ticks.push_back(t);
  g_second_frames += t.play;
  if (++g_second == kSecond) {
    // (a second with no frames is a menu or a pause of the game's, not a slow one)
    if (g_second_frames > 0 && (g_slowest < 0 || g_second_frames < g_slowest)) g_slowest = g_second_frames;
    g_second = g_second_frames = 0;
  }
  if (g_ticks.size() < kTicks) return;
  {
    std::lock_guard lock(g_mutex);
    g_ready.swap(g_ticks);
    g_ready_slowest = g_slowest;
    g_ready_first = g_first_tick;
  }
  g_first_tick += kTicks;
  g_wake.notify_one();
  g_ticks.clear();
  g_ticks.reserve(kTicks);
  g_slowest = -1;
}

void Pause() { g_second = g_second_frames = 0; }

void Stop() {
  if (!g_thread.joinable()) return;
  {
    std::lock_guard lock(g_mutex);
    g_quit = true;
  }
  g_wake.notify_one();
  g_thread.join();
}

}  // namespace txk_timing
#endif   // _WIN32
