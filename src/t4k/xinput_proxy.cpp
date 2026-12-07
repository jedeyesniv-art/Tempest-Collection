// xinput_proxy.cpp - Tempest 4000 helper (Steam app 688140, by Llamasoft / Atari, 2018): skips the game's start-up
// video-mode dialog and starts at the desktop's current resolution and refresh rate.
//
// Built 32-bit as xinput1_4.dll (for Win10\Tempest4000.exe) and xinput1_3.dll (for Win7-8\Tempest4000.exe), placed
// next to the game's exe. The game imports only XInputGetState (ordinal 2) from XInput; this DLL forwards XInput to
// the real system DLL. At load it points the exe's DialogBoxParamW import at a wrapper: for the "Welcome to Tempest
// 4000" dialog (resource 130) it lets the dialog fill its mode list (WM_INITDIALOG), selects the entry matching the
// desktop mode ("W x H @R Hz"; same size with the nearest rate, else the biggest), and sends the dialog the list's
// selection change and "Start Game" - so the game stores and saves that mode and the dialog closes before it is
// ever shown. Hold Shift while the game starts to get the dialog (e.g. for Configure Keyboard).
// Steam Deck / Proton: needs the launch option  WINEDLLOVERRIDES="xinput1_3,xinput1_4=n,b" %command%
// Log: t4k_autostart.log next to the exe (the modes seen and the one chosen).
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <cstdint>
#include <cwchar>

extern "C" IMAGE_DOS_HEADER __ImageBase;   // this DLL's own module (linker-provided)

namespace {

HMODULE g_real = nullptr;
DLGPROC g_orig_proc = nullptr;
decltype(&DialogBoxParamW) g_real_dialog = nullptr;
FILE* g_log = nullptr;

void Log(const char* fmt, ...) {
  if (!g_log) return;
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(g_log, fmt, ap);
  va_end(ap);
  std::fflush(g_log);
}

FARPROC Real(const char* name) {
  if (!g_real) {
    // The system DLL of our own name (xinput1_4.dll / xinput1_3.dll), from the system folder (32-bit: SysWOW64).
    wchar_t self[MAX_PATH], sys[MAX_PATH], path[MAX_PATH];
    GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), self, MAX_PATH);
    const wchar_t* base = wcsrchr(self, L'\\');
    GetSystemDirectoryW(sys, MAX_PATH);
    swprintf(path, MAX_PATH, L"%s%s", sys, base ? base : L"\\xinput1_4.dll");
    g_real = LoadLibraryW(path);
  }
  return g_real ? GetProcAddress(g_real, name) : nullptr;
}

struct ListMode { unsigned w, h; int rate; };

// The game's own table behind the list: one DXGI_MODE_DESC (28 bytes: width, height, refresh numerator, denominator,
// format, scanline order, scaling) per list entry, in list order. Found as the one run of records in writable memory
// whose sizes and rates match every list entry (the raw DXGI list elsewhere still has the modes the game dropped).
DWORD* FindModeTable(const ListMode* modes, int n) {
  DWORD* found = nullptr;
  int hits = 0;
  MEMORY_BASIC_INFORMATION mi;
  for (auto* a = static_cast<BYTE*>(nullptr); VirtualQuery(a, &mi, sizeof(mi)) == sizeof(mi);
       a = static_cast<BYTE*>(mi.BaseAddress) + mi.RegionSize) {
    if (mi.State != MEM_COMMIT || !(mi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) || (mi.Protect & PAGE_GUARD))
      continue;
    auto* p = static_cast<DWORD*>(mi.BaseAddress);
    const size_t words = mi.RegionSize / 4;
    for (size_t i = 0; i + size_t(n) * 7 <= words; ++i) {
      if (p[i] != modes[0].w || p[i + 1] != modes[0].h) continue;
      bool all = true;
      for (int k = 0; k < n && all; ++k) {
        const DWORD* r = p + i + size_t(k) * 7;
        all = r[0] == modes[k].w && r[1] == modes[k].h && r[3] &&
              std::abs(double(r[2]) / r[3] - modes[k].rate) <= 1.0;
      }
      if (all) { found = p + i; ++hits; }
    }
    if (static_cast<BYTE*>(mi.BaseAddress) + mi.RegionSize < static_cast<BYTE*>(mi.BaseAddress)) break;
  }
  Log("mode table: %d match(es)%s\n", hits, hits == 1 ? "" : " - not changed");
  return hits == 1 ? found : nullptr;
}

// Picks the list entry for the desktop's current mode and starts the game with it. False: nothing suitable.
bool StartWithDesktopMode(HWND dlg) {
  HWND list = GetDlgItem(dlg, 2004);
  const int n = list ? int(SendMessageW(list, LB_GETCOUNT, 0, 0)) : 0;
  DEVMODEW dm{};
  dm.dmSize = sizeof(dm);
  EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm);
  int want_w = int(dm.dmPelsWidth), want_h = int(dm.dmPelsHeight), want_r = int(dm.dmDisplayFrequency);
  // Test: T4K_TEST_MODE=1280x800 starts at that size instead of the desktop's (e.g. a Steam Deck's screen in a window).
  if (const char* m = std::getenv("T4K_TEST_MODE")) {
    int w = 0, h = 0;
    if (std::sscanf(m, "%dx%d", &w, &h) == 2 && w > 0 && h > 0) { want_w = w; want_h = h; Log("test mode %dx%d\n", w, h); }
  }
  Log("desktop %dx%d @%d Hz, %d modes in the list\n", want_w, want_h, want_r, n);
  // Score: the desktop's size (exact), else its aspect ratio and the biggest size; then the rate nearest the desktop's.
  int best = -1;
  long long best_score = -1;
  unsigned best_w = 0, best_h = 0;
  static ListMode modes[1024];
  int parsed = 0;
  for (int i = 0; i < n; ++i) {
    wchar_t text[128] = {};
    unsigned w = 0, h = 0;
    int r = 0;
    if (SendMessageW(list, LB_GETTEXTLEN, i, 0) < 127) SendMessageW(list, LB_GETTEXT, i, reinterpret_cast<LPARAM>(text));
    const bool ok = swscanf(text, L"%u x %u @%d", &w, &h, &r) == 3 && w && h;
    if (i < 1024) modes[i] = {w, h, r};
    if (!ok) continue;
    ++parsed;
    const bool same_size = int(w) == want_w && int(h) == want_h;
    const bool same_aspect = want_h && std::abs(double(w) / h - double(want_w) / want_h) < 0.02;
    const long long score = (same_size ? 1LL << 50 : 0) + (same_aspect ? 1LL << 49 : 0) +
                            (long long(w) * h << 10) + (1000 - std::min(1000, std::abs(r - want_r)));
    if (score > best_score) { best_score = score; best = i; best_w = w; best_h = h; }
  }
  if (best < 0) return false;
  wchar_t chosen[128] = {};
  SendMessageW(list, LB_GETTEXT, best, reinterpret_cast<LPARAM>(chosen));
  Log("chosen: %d (%ls)\n", best, chosen);
  SendMessageW(list, LB_SETCURSEL, best, 0);
  g_orig_proc(dlg, WM_COMMAND, MAKEWPARAM(2004, LBN_SELCHANGE), reinterpret_cast<LPARAM>(list));

  // The game keeps only its first 256 DXGI modes, which on a big, fast monitor cuts the desktop's own mode off the
  // list. Then the chosen entry of the game's table becomes the desktop mode before Start Game copies it (the game
  // sizes both its output and its picture from it, and sets "the closest match" of it).
  if ((int(best_w) != want_w || int(best_h) != want_h) && parsed == n && n <= 1024) {
    if (DWORD* table = FindModeTable(modes, n)) {
      DWORD* r = table + size_t(best) * 7;
      Log("table entry %d: %lux%lu @%lu/%lu -> %dx%d @%d/1\n", best, r[0], r[1], r[2], r[3], want_w, want_h, want_r);
      r[0] = DWORD(want_w);
      r[1] = DWORD(want_h);
      r[2] = DWORD(want_r);
      r[3] = 1;
    }
  }
  g_orig_proc(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(dlg, IDOK)));
  return true;
}

INT_PTR CALLBACK WrapperProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
  const INT_PTR r = g_orig_proc(dlg, msg, wp, lp);
  if (msg == WM_INITDIALOG) {
    // The list is filled by now: answer it before the dialog is shown (EndDialog during WM_INITDIALOG means it
    // never appears). If it is not filled yet, try once more from the message loop.
    if (!StartWithDesktopMode(dlg)) PostMessageW(dlg, WM_APP + 0x54, 0, 0);
  } else if (msg == WM_APP + 0x54) {
    if (!StartWithDesktopMode(dlg)) Log("no mode to pick: the dialog stays\n");
  }
  return r;
}

INT_PTR WINAPI HookDialogBoxParamW(HINSTANCE inst, LPCWSTR tmpl, HWND parent, DLGPROC proc, LPARAM lp) {
  const bool welcome = IS_INTRESOURCE(tmpl) && LOWORD(reinterpret_cast<ULONG_PTR>(tmpl)) == 130;
  if (!welcome || (GetAsyncKeyState(VK_SHIFT) & 0x8000)) {
    if (welcome) Log("Shift held: the dialog is shown\n");
    return g_real_dialog(inst, tmpl, parent, proc, lp);
  }
  g_orig_proc = proc;
  return g_real_dialog(inst, tmpl, parent, WrapperProc, lp);
}

// Points the exe's import of user32!DialogBoxParamW at the hook.
void HookImport() {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
  const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
    if (_stricmp(reinterpret_cast<char*>(base + imp->Name), "USER32.dll") != 0) continue;
    auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk
                                                                                       : imp->FirstThunk));
    auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
    for (; names->u1.AddressOfData; ++names, ++slots) {
      if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
      auto* by_name = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
      if (std::strcmp(reinterpret_cast<char*>(by_name->Name), "DialogBoxParamW") != 0) continue;
      DWORD old = 0;
      VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE, &old);
      g_real_dialog = reinterpret_cast<decltype(&DialogBoxParamW)>(slots->u1.Function);
      slots->u1.Function = reinterpret_cast<ULONG_PTR>(&HookDialogBoxParamW);
      VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), old, &old);
      Log("DialogBoxParamW hooked\n");
      return;
    }
  }
  Log("DialogBoxParamW import not found: nothing hooked\n");
}

// ---- Full 16:9 width on narrower screens ("Vert+"; 2026-12-07, a player: the fourth warp gem was cut off on the Deck's
// 16:10 screen; owner: "keeping the width in tempest is key, and adding height is more helpful").
// The game's 3D views keep a fixed vertical field of view (45 degrees: tan(pi/8); one view takes tan(x * pi/4)) and
// divide the width by the screen's aspect, so a screen narrower than 16:9 loses picture at the sides (Hor-). Each view
// setup is: movsd / mulsd xmm0, [angle] ; call tan (the CRT's SSE2 tan: argument and result in xmm0) ; then
// 1 / (aspect * t) and 1 / t into the projection. We point those tan calls at WideTan, which returns
// tan * max(1, (16/9) / aspect): the horizontal scale then equals 16:9's and the extra room goes to the height.
// Found by pattern (the Win10 and Win7-8 exes are different builds): the angle constant is pi/8 or pi/4 and the view
// reads the render width, [object + 0x2b2c] (height + 0x2b30), within 0x80 bytes - 6 views in each exe (a square
// view drawn into a texture has no width read and is left alone). The aspect is the game's own: the object pointer is
// the global the code near those reads loads (mov reg, [global]); checked for a sane size before use.
// Off: T4K_VERT_PLUS=0 in the environment. Only the overlay views use it now (WideTanC: views 4 + 5).
uintptr_t g_screen_globals[16];
int g_screen_global_count = 0;
volatile LONG g_aspect_logged_w = 0, g_aspect_logged_h = 0;

bool ReadScreenSize(int* w, int* h) {
  for (int i = 0; i < g_screen_global_count; ++i) {
    __try {
      const auto obj = *reinterpret_cast<const BYTE* const*>(g_screen_globals[i]);
      if (!obj) continue;
      const int ww = *reinterpret_cast<const int*>(obj + 0x2b2c);
      const int hh = *reinterpret_cast<const int*>(obj + 0x2b30);
      if (ww >= 320 && ww <= 16384 && hh >= 200 && hh <= 16384) { *w = ww; *h = hh; return true; }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
  }
  return false;
}

// Per view (the order found; test: T4K_VIEW_K=k0,k1,... overrides each view's factor, "-" = the normal one) and a
// count of each view's use, logged every 10 s (test: T4K_VIEW_LOG=1), to tell the HUD's view from the play area's.
constexpr int kMaxViews = 8;
double g_view_k[kMaxViews];
volatile LONG g_view_calls[kMaxViews];
bool g_view_log = false;

extern "C" double __cdecl WideTanC(int view, double angle) {
  const double t = std::tan(angle);
  if (view >= 0 && view < kMaxViews) InterlockedIncrement(&g_view_calls[view]);
  {   // (every run, for the first 3 minutes: which views the title / play use; T4K_VIEW_LOG=1: all the time)
    static ULONGLONG next = 0, stop = GetTickCount64() + 180000;
    const ULONGLONG now = GetTickCount64();
    if (now >= next && (g_view_log || now < stop)) {
      next = now + 10000;
      Log("view uses:");
      for (int i = 0; i < kMaxViews; ++i) Log(" %ld", InterlockedExchange(&g_view_calls[i], 0));
      Log("\n");
    }
  }
  int w = 0, h = 0;
  if (!ReadScreenSize(&w, &h)) return t;
  const double aspect = double(w) / double(h);
  // The 16:9 width only for the overlay (views 4 and 5: title logo, text, menus - and, we expect, the HUD with the warp
  // gems); the play area (views 0 - 3) keeps the game's own framing, as big as the game draws it at this height.
  // (Owner 2026-12-07 on the Deck, the 16:9 width on every view: "quite zoomed out ... the HUD should be our key".)
  // Measured on the title at 1280x800: view 0 = the tunnel behind, view 5 = logo + text, view 4 no visible change.
  const bool overlay = view == 4 || view == 5;
  double k = overlay ? std::max(1.0, (16.0 / 9.0) / aspect) : 1.0;
  if (view >= 0 && view < kMaxViews && g_view_k[view] > 0) k = g_view_k[view];
  if (InterlockedExchange(&g_aspect_logged_w, w) != w || InterlockedExchange(&g_aspect_logged_h, h) != h)
    Log("screen %d x %d (aspect %.4f): view height x %.4f\n", w, h, aspect, std::max(1.0, (16.0 / 9.0) / aspect));
  return t * k;
}

// The game's tan convention: the argument in xmm0, the result in xmm0 (clobbers only the usual scratch registers).
// One stub per view, passing its number.
#define WIDE_TAN_STUB(n)                 \
  __declspec(naked) void WideTan##n() {  \
    __asm sub esp, 8                     \
    __asm movsd qword ptr [esp], xmm0    \
    __asm push n                         \
    __asm call WideTanC                  \
    __asm add esp, 4                     \
    __asm fstp qword ptr [esp]           \
    __asm movsd xmm0, qword ptr [esp]    \
    __asm add esp, 8                     \
    __asm ret                            \
  }
WIDE_TAN_STUB(0)
WIDE_TAN_STUB(1)
WIDE_TAN_STUB(2)
WIDE_TAN_STUB(3)
WIDE_TAN_STUB(4)
WIDE_TAN_STUB(5)
WIDE_TAN_STUB(6)
WIDE_TAN_STUB(7)
void (*const kWideTan[kMaxViews])() = {WideTan0, WideTan1, WideTan2, WideTan3, WideTan4, WideTan5, WideTan6, WideTan7};

void PatchWideViews() {
  const char* off = std::getenv("T4K_VERT_PLUS");
  if (off && off[0] == '0') { Log("16:9 width: off (T4K_VERT_PLUS=0)\n"); return; }
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  const uintptr_t lo = uintptr_t(base), hi = lo + nt->OptionalHeader.SizeOfImage;
  auto* sec = IMAGE_FIRST_SECTION(nt);
  BYTE* text = nullptr;
  size_t size = 0;
  for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
    if (std::memcmp(sec[i].Name, ".text", 6) == 0) { text = base + sec[i].VirtualAddress; size = sec[i].Misc.VirtualSize; }
  if (!text) { Log("16:9 width: no .text section\n"); return; }
  const BYTE kWidth[4] = {0x2c, 0x2b, 0x00, 0x00};   // the displacement of [object + 0x2b2c]
  int patched = 0;
  g_view_log = std::getenv("T4K_VIEW_LOG") != nullptr;
  if (const char* list = std::getenv("T4K_VIEW_K")) {   // (test)
    int i = 0;
    for (const char* q = list; *q && i < kMaxViews; ++i) {
      g_view_k[i] = std::atof(q);   // ("-" reads as 0 = the normal factor)
      q = std::strchr(q, ',');
      if (!q) break;
      ++q;
    }
  }
  for (size_t i = 0; i + 24 < size; ++i) {
    const BYTE* p = text + i;
    if (p[0] != 0xF2 || p[1] != 0x0F || (p[2] != 0x10 && p[2] != 0x59) || p[3] != 0x05) continue;   // movsd/mulsd xmm0,[d]
    uintptr_t d;
    std::memcpy(&d, p + 4, 4);
    if (d < lo || d + 8 > hi) continue;
    double angle;
    std::memcpy(&angle, reinterpret_cast<const void*>(d), 8);
    if (std::fabs(angle - 0.39269908) > 1e-6 && std::fabs(angle - 0.78539816) > 1e-6) continue;   // pi/8, pi/4
    const BYTE* call = nullptr;
    for (int j = 8; j < 24; ++j)
      if (p[j] == 0xE8) { call = p + j; break; }
    if (!call) continue;
    const BYTE* from = std::max<const BYTE*>(text, p - 0x80);
    const BYTE* to = std::min<const BYTE*>(text + size, p + 0x80);
    const BYTE* width = std::search(from, to, kWidth, kWidth + 4);
    if (width == to) continue;
    // The object's global: mov reg, [global] (8B, mod 00 rm 101) or mov eax, [global] (A1) before the site.
    for (const BYTE* q = from; q + 6 <= p; ++q) {
      uintptr_t g = 0;
      if (q[0] == 0x8B && (q[1] & 0xC7) == 0x05) std::memcpy(&g, q + 2, 4);
      else if (q[0] == 0xA1) std::memcpy(&g, q + 1, 4);
      if (g < lo || g + 4 > hi) continue;
      bool known = false;
      for (int k = 0; k < g_screen_global_count; ++k) known |= g_screen_globals[k] == g;
      if (!known && g_screen_global_count < 16) g_screen_globals[g_screen_global_count++] = g;
    }
    if (patched >= kMaxViews) break;
    const int32_t rel = int32_t(reinterpret_cast<uintptr_t>(kWideTan[patched]) - (uintptr_t(call) + 5));
    DWORD old = 0;
    VirtualProtect(const_cast<BYTE*>(call + 1), 4, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy(const_cast<BYTE*>(call + 1), &rel, 4);
    VirtualProtect(const_cast<BYTE*>(call + 1), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), call, 5);
    Log("16:9 width: view %d at %08x (angle %.4f) -> wide tan\n", patched, unsigned(uintptr_t(call)), angle);
    ++patched;
  }
  Log("16:9 width: %d views, %d object globals\n", patched, g_screen_global_count);
}

}  // namespace

extern "C" {

// XInput, forwarded to the system DLL (the ordinals of xinput1_4 / xinput1_3: the game imports ordinal 2).
DWORD WINAPI XInputGetState(DWORD user, void* state) {
  static auto f = reinterpret_cast<DWORD(WINAPI*)(DWORD, void*)>(Real("XInputGetState"));
  return f ? f(user, state) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI XInputSetState(DWORD user, void* vib) {
  static auto f = reinterpret_cast<DWORD(WINAPI*)(DWORD, void*)>(Real("XInputSetState"));
  return f ? f(user, vib) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI XInputGetCapabilities(DWORD user, DWORD flags, void* caps) {
  static auto f = reinterpret_cast<DWORD(WINAPI*)(DWORD, DWORD, void*)>(Real("XInputGetCapabilities"));
  return f ? f(user, flags, caps) : ERROR_DEVICE_NOT_CONNECTED;
}
void WINAPI XInputEnable(BOOL enable) {
  static auto f = reinterpret_cast<void(WINAPI*)(BOOL)>(Real("XInputEnable"));
  if (f) f(enable);
}
DWORD WINAPI XInputGetBatteryInformation(DWORD user, BYTE type, void* info) {
  static auto f = reinterpret_cast<DWORD(WINAPI*)(DWORD, BYTE, void*)>(Real("XInputGetBatteryInformation"));
  return f ? f(user, type, info) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI XInputGetKeystroke(DWORD user, DWORD reserved, void* key) {
  static auto f = reinterpret_cast<DWORD(WINAPI*)(DWORD, DWORD, void*)>(Real("XInputGetKeystroke"));
  return f ? f(user, reserved, key) : ERROR_DEVICE_NOT_CONNECTED;
}

}  // extern "C"

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(inst);
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (wchar_t* slash = wcsrchr(path, L'\\')) wcscpy(slash + 1, L"t4k_autostart.log");
    g_log = _wfopen(path, L"w");
    // The game is not DPI aware: with Windows display scaling (e.g. 200% on a 4K screen) it would see a scaled-down
    // screen and window and lay its picture out for that inside the real-size output (a quarter of the screen). Made
    // per-monitor aware before it opens any window, it sees the real pixels. (No scaling on the Deck: no change.)
    // Process-wide first; if that is refused (already set), the main thread (our DllMain runs on it at start-up, and
    // windows take the awareness of the thread that creates them).
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    using SetCtx = BOOL(WINAPI*)(HANDLE);
    using SetThreadCtx = HANDLE(WINAPI*)(HANDLE);
    const HANDLE kPerMonitorV2 = reinterpret_cast<HANDLE>(-4);
    auto set_process = reinterpret_cast<SetCtx>(GetProcAddress(u32, "SetProcessDpiAwarenessContext"));
    auto set_thread = reinterpret_cast<SetThreadCtx>(GetProcAddress(u32, "SetThreadDpiAwarenessContext"));
    if (set_process && set_process(kPerMonitorV2)) {
      Log("DPI aware: process, per monitor v2\n");
    } else {
      const DWORD err = GetLastError();
      const HANDLE prev = set_thread ? set_thread(kPerMonitorV2) : nullptr;
      Log("DPI aware: process refused (error %lu); main thread %s\n", err, prev ? "set" : "refused too");
      if (!set_process && !set_thread) Log("DPI aware (old Windows): %s\n", SetProcessDPIAware() ? "yes" : "no");
    }
    HookImport();
    PatchWideViews();
  }
  return TRUE;
}
