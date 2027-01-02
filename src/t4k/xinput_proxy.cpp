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
// Also: the 16:9 width on narrower screens (PatchWideViews) and spinner / mouse controls (PatchClawStep; settings in
// t4k_helper.txt beside the exe, written by the launcher).
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <cmath>
#include <cstdint>
#include <cwchar>

extern "C" IMAGE_DOS_HEADER __ImageBase;   // this DLL's own module (linker-provided)

namespace {

HMODULE g_real = nullptr;
DLGPROC g_orig_proc = nullptr;
decltype(&DialogBoxParamW) g_real_dialog = nullptr;
decltype(&CreateWindowExA) g_real_create = nullptr;
FILE* g_log = nullptr;

void Log(const char* fmt, ...) {
  if (!g_log) return;
  static const ULONGLONG since = GetTickCount64();
  std::fprintf(g_log, "%7.2f ", double(GetTickCount64() - since) / 1000.0);
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(g_log, fmt, ap);
  va_end(ap);
  std::fflush(g_log);
}

// A CRASH IN THE LOG (2026-12-23: the game went mid-play on the Deck and nothing said how): what, where, the registers
// and the stack's words that point into the game's own code (its callers), as offsets from where the exe is loaded.
// First chance: a fault the game handles is logged too, so the last lines count. The first eight only.
LONG CALLBACK CrashLog(EXCEPTION_POINTERS* ep) {
  const EXCEPTION_RECORD& r = *ep->ExceptionRecord;
  switch (r.ExceptionCode) {
    case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_IN_PAGE_ERROR: case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION: case EXCEPTION_INT_DIVIDE_BY_ZERO: case EXCEPTION_STACK_OVERFLOW:
    case 0xC0000374:   // (the heap found damaged)
    case 0xE06D7363:   // (a C++ exception)
      break;
    default: return EXCEPTION_CONTINUE_SEARCH;
  }
  static volatile LONG told = 0;
  if (InterlockedIncrement(&told) > 8) return EXCEPTION_CONTINUE_SEARCH;
  HMODULE mod = nullptr;
  char name[MAX_PATH] = "?";
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     static_cast<LPCSTR>(r.ExceptionAddress), &mod);
  if (mod) GetModuleFileNameA(mod, name, sizeof name);
  const char* file = std::strrchr(name, '\\');
  Log("CRASH %08lx at %p (%s + %lx), thread %lu\n", r.ExceptionCode, r.ExceptionAddress, file ? file + 1 : name,
      mod ? DWORD(ULONG_PTR(r.ExceptionAddress) - ULONG_PTR(mod)) : 0, GetCurrentThreadId());
  if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2)
    Log("  %s %08lx\n", r.ExceptionInformation[0] == 1 ? "writing" : r.ExceptionInformation[0] == 8 ? "running" : "reading",
        DWORD(r.ExceptionInformation[1]));
  const CONTEXT& c = *ep->ContextRecord;
  Log("  eax %08lx ebx %08lx ecx %08lx edx %08lx esi %08lx edi %08lx ebp %08lx esp %08lx\n", c.Eax, c.Ebx, c.Ecx, c.Edx,
      c.Esi, c.Edi, c.Ebp, c.Esp);
  if (r.ExceptionCode == EXCEPTION_STACK_OVERFLOW) return EXCEPTION_CONTINUE_SEARCH;   // (no room for more)
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  const DWORD lo = DWORD(ULONG_PTR(base)) + nt->OptionalHeader.BaseOfCode, hi = lo + nt->OptionalHeader.SizeOfCode;
  const DWORD end = DWORD(ULONG_PTR(reinterpret_cast<NT_TIB*>(NtCurrentTeb())->StackBase));
  char line[400] = "";
  size_t at = 0;
  int found = 0;
  for (DWORD p = c.Esp & ~3u; p + 4 <= end && p < c.Esp + 0x4000 && found < 32; p += 4) {
    const DWORD v = *reinterpret_cast<const DWORD*>(ULONG_PTR(p));
    if (v < lo || v >= hi) continue;
    at += size_t(std::snprintf(line + at, sizeof line - at, " %lx", v - DWORD(ULONG_PTR(base))));
    ++found;
  }
  Log("  the stack, in the game's code:%s\n", line);
  return EXCEPTION_CONTINUE_SEARCH;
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

HWND WINAPI HookCreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h,
                                HWND parent, HMENU menu, HINSTANCE inst, LPVOID param);

// The Atari video at the start (Assets\\Atari.mp4): the game plays it with MFPlay in its first window, and when
// MFPCreateMediaPlayer fails it goes straight on - destroys that window and makes the game's (the path it takes after
// the video). With skip_intro = 1 it fails on purpose.
using MFPCreate = HRESULT(WINAPI*)(LPCWSTR, BOOL, DWORD, void*, HWND, void**);
MFPCreate g_real_mfp = nullptr;
bool g_skip_intro_setting();
HRESULT WINAPI HookMFPCreateMediaPlayer(LPCWSTR url, BOOL start, DWORD opts, void* cb, HWND w, void** player) {
  if (g_skip_intro_setting()) {
    Log("Atari video skipped\n");
    if (player) *player = nullptr;
    return E_FAIL;
  }
  return g_real_mfp(url, start, opts, cb, w, player);
}

DWORD WINAPI GameGetState(DWORD user, void* state);
void** g_xi_slot = nullptr;   // the game's XInputGetState import
void KeepImport();

// Points the exe's imports of user32!DialogBoxParamW, CreateWindowExA and MFPlay!MFPCreateMediaPlayer at our hooks,
// and its XInputGetState import at GameGetState.
void HookImport() {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
  const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  int hooked = 0;
  for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
    const char* dll = reinterpret_cast<char*>(base + imp->Name);
    if (_stricmp(dll, "USER32.dll") != 0 && _stricmp(dll, "MFPlay.DLL") != 0) continue;
    auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk
                                                                                       : imp->FirstThunk));
    auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
    for (; names->u1.AddressOfData; ++names, ++slots) {
      if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
      auto* by_name = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
      const char* fn = reinterpret_cast<char*>(by_name->Name);
      ULONG_PTR hook = 0;
      if (std::strcmp(fn, "DialogBoxParamW") == 0) {
        g_real_dialog = reinterpret_cast<decltype(&DialogBoxParamW)>(slots->u1.Function);
        hook = reinterpret_cast<ULONG_PTR>(&HookDialogBoxParamW);
      } else if (std::strcmp(fn, "MFPCreateMediaPlayer") == 0) {
        g_real_mfp = reinterpret_cast<MFPCreate>(slots->u1.Function);
        hook = reinterpret_cast<ULONG_PTR>(&HookMFPCreateMediaPlayer);
      } else if (std::strcmp(fn, "CreateWindowExA") == 0) {
        g_real_create = reinterpret_cast<decltype(&CreateWindowExA)>(slots->u1.Function);
        hook = reinterpret_cast<ULONG_PTR>(&HookCreateWindowExA);
      } else {
        continue;
      }
      DWORD old = 0;
      VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE, &old);
      slots->u1.Function = hook;
      VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), old, &old);
      Log("%s hooked\n", fn);
      ++hooked;
    }
  }
  if (hooked < 3) Log("imports: %d of 3 hooked\n", hooked);
  // The game's XInputGetState import (XINPUT1_4 / XINPUT1_3, ordinal 2) -> GameGetState, an internal function, not
  // this DLL's export: Steam's overlay (Steam Input on: a Steam Controller, a Deck, a PlayStation pad ...) diverts the
  // XInputGetState of every XInput DLL in the game to its own pad - ours too - so the mouse buttons never reached the
  // game (owner, 2026-12-12, Steam Controller trackpad: the claw turned, mouse 1 / 2 did nothing; the log had no 13 s
  // "diag:" line, written only from here). As the TxK PC beta's helper (2026-12-04). KeepImport keeps it ours.
  for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
    const char* dll = reinterpret_cast<char*>(base + imp->Name);
    if (_strnicmp(dll, "XINPUT", 6) != 0) continue;
    auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk
                                                                                       : imp->FirstThunk));
    auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
    for (; names->u1.AddressOfData; ++names, ++slots) {
      const bool get_state =
          IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)
              ? IMAGE_ORDINAL(names->u1.Ordinal) == 2
              : std::strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name,
                            "XInputGetState") == 0;
      if (!get_state) continue;
      g_xi_slot = reinterpret_cast<void**>(&slots->u1.Function);
      Log("XInputGetState import (%s) -> ours\n", dll);
      KeepImport();
    }
  }
  if (!g_xi_slot) Log("XInputGetState import not found\n");
}

// (tests: T4K_TEST_ENDING) STEAM KEPT OUT: the ending gives the "finished the game" achievement and leaving it sends
// the score to the leaderboard - a scripted run must do neither on the player's account. SteamAPI_Init fails here;
// the game says "WARNING Steam NOT running" in a message box (answered for it) and plays on without Steam.
bool __cdecl TestSteamInit() { return false; }
int WINAPI TestMessageBoxA(HWND, LPCSTR text, LPCSTR, UINT) {
  Log("test: message box answered: %s\n", text ? text : "");
  return IDOK;
}
void TestNoSteam() {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  int done = 0;
  for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
    auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk
                                                                                       : imp->FirstThunk));
    auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
    for (; names->u1.AddressOfData; ++names, ++slots) {
      if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
      const char* fn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name;
      ULONG_PTR hook = 0;
      if (std::strcmp(fn, "SteamAPI_Init") == 0) hook = reinterpret_cast<ULONG_PTR>(&TestSteamInit);
      if (std::strcmp(fn, "MessageBoxA") == 0) hook = reinterpret_cast<ULONG_PTR>(&TestMessageBoxA);
      if (!hook) continue;
      DWORD old = 0;
      VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE, &old);
      slots->u1.Function = hook;
      VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), old, &old);
      ++done;
    }
  }
  Log("test: Steam kept out (%d of 2 imports)\n", done);
  if (done != 2) {   // (never go on to the ending with Steam in)
    Log("test: not safe to run - ending\n");
    TerminateProcess(GetCurrentProcess(), 3);
  }
}

// Puts the game's XInputGetState import back on GameGetState if anything rewrote it (cheap: one compare). Called from
// the game window's procedure and the claw update.
void KeepImport() {
  if (!g_xi_slot || *g_xi_slot == reinterpret_cast<void*>(&GameGetState)) return;
  static int told = 0;
  if (told++ < 3) Log("XInputGetState import was %p: set to ours\n", *g_xi_slot);
  DWORD old;
  if (VirtualProtect(g_xi_slot, sizeof(void*), PAGE_READWRITE, &old)) {
    *g_xi_slot = reinterpret_cast<void*>(&GameGetState);
    VirtualProtect(g_xi_slot, sizeof(void*), old, &old);
  }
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

// ---- Test switches (scripted runs; nothing here acts without them).
// T4K_TEST_PAD=T:what[:len],... : a scripted pad on user 0 from T seconds after start, for len seconds (default 0.15).
//   what = a b x y lb rb start back up down left right (buttons / d-pad), lx=V / ly=V (left stick, -1..1),
//   mdx=N (N mouse counts, all at once on the first claw update from T: the spinner), mleft mright mmid (mouse
//   buttons). With a scripted pad the claw position is logged (on mouse moves and every 0.5 s).
//   The game takes a new state only when the packet number changes: ours counts up on every read.
//   Only mouse steps (or "none"): no pad at all, for mouse-only runs.
// T4K_TEST_DUMP=T,T,... : writes the game object ([global] + 0x12000 bytes) to t4k_dump_<T>.bin beside the exe.
//   T4K_TEST_GAME=hex: that global (default 543ec0 = the Win10 build's).
// T4K_TEST_ENDING=T : from T seconds, in play, the game is marked finished (as level 100's end does): the ending.
//   Steam is kept out of such a run (TestNoSteam: no achievement, no score sent).
//   T4K_TEST_NO_ENDING_FIX=1: the ending as the game has it (no way out).
struct TestStep { double t, len; WORD buttons; float lx, ly; int mdx, mbuttons; bool used; };
TestStep g_test_steps[256];
int g_test_count = 0;
bool g_test_pad = false;
bool g_test_has_pad = false;   // (a step that is not the mouse's)
double g_test_dump[64];
bool g_test_dumped[64];
int g_test_dump_count = 0;
uintptr_t g_test_game = 0x543ec0;
double g_test_ending = 0;   // (T4K_TEST_ENDING=T: the ending from T seconds, in play)
ULONGLONG g_start_ms = 0;

double Seconds() { return double(GetTickCount64() - g_start_ms) / 1000.0; }

int g_test_web = -1;   // (T4K_TEST_WEB=n: every web built is level n's, 1 .. 100; needs T4K_TEST_ENDING: no Steam)

void ParseTestSwitches() {
  if (const char* s = std::getenv("T4K_TEST_PAD")) {
    g_test_pad = true;   // ("none": no pad at all)
    for (const char* q = s; *q && g_test_count < 256;) {
      TestStep st{std::atof(q), 0.15, 0, 0, 0, 0, 0, false};
      const char* c = std::strchr(q, ':');
      const char* end = std::strchr(q, ',');
      if (!end) end = q + std::strlen(q);
      if (c && c < end) {
        char what[32] = {};
        const char* w = c + 1;
        const char* c2 = static_cast<const char*>(std::memchr(w, ':', size_t(end - w)));
        std::memcpy(what, w, std::min<size_t>(31, size_t((c2 ? c2 : end) - w)));
        if (c2) st.len = std::atof(c2 + 1);
        static const struct { const char* n; WORD b; } kButtons[] = {
            {"up", 0x1}, {"down", 0x2}, {"left", 0x4}, {"right", 0x8}, {"start", 0x10}, {"back", 0x20},
            {"lb", 0x100}, {"rb", 0x200}, {"a", 0x1000}, {"b", 0x2000}, {"x", 0x4000}, {"y", 0x8000}};
        for (const auto& k : kButtons)
          if (std::strcmp(what, k.n) == 0) st.buttons = k.b;
        if (std::strncmp(what, "lx=", 3) == 0) st.lx = float(std::atof(what + 3));
        if (std::strncmp(what, "ly=", 3) == 0) st.ly = float(std::atof(what + 3));
        if (std::strncmp(what, "mdx=", 4) == 0) st.mdx = std::atoi(what + 4);
        if (std::strcmp(what, "mleft") == 0) st.mbuttons = 1;
        if (std::strcmp(what, "mright") == 0) st.mbuttons = 2;
        if (std::strcmp(what, "mmid") == 0) st.mbuttons = 4;
        if (st.buttons || st.lx || st.ly) g_test_has_pad = true;
        g_test_steps[g_test_count++] = st;
      }
      q = *end ? end + 1 : end;
    }
    Log("test pad: %d steps\n", g_test_count);
  }
  if (const char* s = std::getenv("T4K_TEST_DUMP")) {
    for (const char* q = s; *q && g_test_dump_count < 64;) {
      g_test_dump[g_test_dump_count++] = std::atof(q);
      const char* end = std::strchr(q, ',');
      q = end ? end + 1 : q + std::strlen(q);
    }
  }
  if (const char* s = std::getenv("T4K_TEST_GAME")) g_test_game = std::strtoul(s, nullptr, 16);
  if (const char* s = std::getenv("T4K_TEST_ENDING")) g_test_ending = std::atof(s);
  if (const char* s = std::getenv("T4K_TEST_WEB"))
    if (g_test_ending > 0) g_test_web = std::max(1, std::min(100, std::atoi(s))) - 1;
}

void TestDumps() {
  const double now = Seconds();
  for (int i = 0; i < g_test_dump_count; ++i) {
    if (g_test_dumped[i] || now < g_test_dump[i]) continue;
    g_test_dumped[i] = true;
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (wchar_t* slash = wcsrchr(path, L'\\')) swprintf(slash + 1, 64, L"t4k_dump_%g.bin", g_test_dump[i]);
    static BYTE buf[0x12000];
    uintptr_t obj = 0;
    __try {
      obj = *reinterpret_cast<const uintptr_t*>(uintptr_t(GetModuleHandleW(nullptr)) + g_test_game - 0x400000);
      std::memcpy(buf, reinterpret_cast<const void*>(obj), sizeof(buf));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      Log("dump %g: game object %08x not readable\n", g_test_dump[i], unsigned(obj));
      continue;
    }
    if (FILE* f = _wfopen(path, L"wb")) {
      std::fwrite(buf, 1, sizeof(buf), f);
      std::fclose(f);
    }
    Log("dump %g: game object %08x at %.2f s\n", g_test_dump[i], unsigned(obj), now);
  }
}

// The scripted pad's state now (XINPUT_STATE layout: packet, buttons, triggers, LX, LY, RX, RY).
void TestPadState(void* state) {
  static DWORD packet = 0;
  auto* p = static_cast<BYTE*>(state);
  std::memset(p, 0, 16);
  const double now = Seconds();
  WORD buttons = 0;
  float lx = 0, ly = 0;
  for (int i = 0; i < g_test_count; ++i) {
    const TestStep& st = g_test_steps[i];
    if (now < st.t || now >= st.t + st.len) continue;
    buttons |= st.buttons;
    if (st.lx) lx = st.lx;
    if (st.ly) ly = st.ly;
  }
  const DWORD pk = ++packet;
  const SHORT sx = SHORT(std::max(-1.0f, std::min(1.0f, lx)) * 32767), sy = SHORT(std::max(-1.0f, std::min(1.0f, ly)) * 32767);
  std::memcpy(p, &pk, 4);
  std::memcpy(p + 4, &buttons, 2);
  std::memcpy(p + 8, &sx, 2);
  std::memcpy(p + 10, &sy, 2);
}

// The scripted mouse now: counts for one claw update, and buttons (1 left, 2 right, 4 middle).
int TestMouseDx() {
  const double now = Seconds();
  int dx = 0;
  for (int i = 0; i < g_test_count; ++i)
    if (g_test_steps[i].mdx && !g_test_steps[i].used && now >= g_test_steps[i].t) {
      dx += g_test_steps[i].mdx;
      g_test_steps[i].used = true;
    }
  return dx;
}
int TestMouseButtons() {
  const double now = Seconds();
  int b = 0;
  for (int i = 0; i < g_test_count; ++i)
    if (now >= g_test_steps[i].t && now < g_test_steps[i].t + g_test_steps[i].len) b |= g_test_steps[i].mbuttons;
  return b;
}

// ---- Spinner / mouse (2026-12-09; owner: "add mouse/spinner to T4K's helper"). USB spinners are mice. As T2K / T81:
// relative mouse X, 64 counts a lane at 1x (setting "mouse" in t4k_helper.txt beside the exe, written by the launcher;
// 0 = off; "mouse_reverse" = 1 the other way), mouse left = fire (A), middle = Superzapper (B), right = jump (RT).
// The game has no mouse of its own. Its claw (object esi in the claw update, 0x41d8b0 in both builds) keeps a
// position in lanes, a double at [claw + 0x28], and a velocity [claw + 0x40] built from the stick (stick X x
// [game + 0x7388], -1 here: stick right lowers the position); each update adds velocity x frame step to the position,
// then wraps it on a closed web or stops it at an open web's ends ([game + 0x7384] - 1). We add the mouse's lanes to
// that step (cvtps2pd xmm1,xmm0 / addsd xmm1,[esi+0x28] / movsd [esi+0x28],xmm1 -> a jump to ClawStub), so the game's
// own wrap / stop code takes it from there. Mouse counts go into travel still to do (capped at 3 lanes), spent at up to
// "mouse_top_speed" lanes a second (45 = 0.75 lanes a 60 Hz frame; [game + 0x24] = the frame step in 60ths;
// 0 = uncapped: all of it at once, no 3-lane cap), stopped at an open web's ends (the rest dropped, so turning back
// answers at once); counts from menus / pause (no claw update for 0.15 s) are dropped.
// Mouse input: raw input on the game's window (CreateWindowExA hooked, the window subclassed for WM_INPUT).
constexpr int kGameStep = 0x24, kGameWeb = 0x6474, kGameWebEnds = 0x7384, kGameClosed = 0x735b;
constexpr int kWebClosedMask = 0xc0, kClawGame = 0x20, kClawPos = 0x28;
// The claw's facing (float, -1 / 1): the claw update sets it to the sign of stick x factor (= the way the position
// moves) whenever the stick is pushed (0x41db45), and eases [claw + 0x4cc] (0 .. 1, starts at 1) towards that side 0.05
// a frame; 0x4cc picks between the claw's two ends (0x4184ff ..: its points, where shots leave). The mouse never
// touched the stick, so the claw kept facing one way and every shot left from one side (a Deck spinner player,
// 2026-12-13; TxK PC beta the same). Set from the mouse's own movement now.
constexpr int kClawFacing = 0x4d0;
int g_stick_factor_off = 0x7388;   // (read from the code)
double g_mouse_rate = 1.0;         // lanes per 64 counts; 0 = off
bool g_mouse_reverse = false;
double g_mouse_top_speed = 0;   // lanes a second; 0 = uncapped (the default; no t4k_helper.txt too)
// What each mouse button does (left, right, middle, side "back" X1, side "forward" X2): t4k_helper.txt
// mouse_left = fire / jump / zap / pause / menu / none (launcher CONTROLS), defaults left fire, right jump, middle zap.
enum MouseAction { kNone, kFire, kJump, kZap, kPause, kMenu };
const char* const kActionNames[] = {"none", "fire", "jump", "zap", "pause", "menu"};
const char* const kButtonKeys[] = {"mouse_left", "mouse_right", "mouse_middle", "mouse_x1", "mouse_x2"};
int g_mouse_action[5] = {kFire, kJump, kZap, kNone, kNone};
bool g_skip_intro = false;         // skip_intro = 1: no Atari video at the start
bool g_music_wav = true;           // music_wav = 0: the music as the game picks it (xWMA); see THE MUSIC
int g_soundtrack = 0;              // soundtrack = t4k / mod / txk: the one a game starts with (Y swaps them on the level select)
constexpr const char* kSoundtracks[3] = {"t4k", "mod", "txk"};
bool g_close_camera = true;        // camera = 1: as close as TxK's, following the claw; 0: the game's own; RB swaps (PatchCamera)
volatile LONG g_mouse_dx = 0;      // counts since the last claw update
volatile LONG g_mouse_buttons = 0; // 1 left, 2 right, 4 middle
bool g_mouse_pressed_once = false; // a mouse button seen: may stand in for a pad
double g_travel = 0;               // lanes still to move
uintptr_t g_claw_return = 0;
double g_claw_add = 0;
HWND g_game_window = nullptr;
LONG g_raw_events = 0;

bool g_skip_intro_setting() { return g_skip_intro; }

// Mouse input routes (2026-12-13: a player's spinner lagged while its fire button - the keyboard's X - was held).
// The game handles one window message a frame; a held key's auto-repeat (~30 a second) and WM_MOUSEMOVE kept the raw
// input waiting behind them, so with only "window" the claw fell further behind the longer fire was held (measured,
// SendInput 500 Hz + X repeating: queued 15 -> 47 -> 131 -> 198 ms, max 328; claw updates with counts 120 -> 1 a
// second). DEFAULT "claw": the same registration, and every claw update takes all waiting WM_INPUT itself (X held:
// ~4 ms, max 16, every update). t4k_helper_test.txt beside the exe (the launcher never writes it) can choose:
// mouse_route = window (the game's dispatch only, as up to 2.0.3) / claw / thread (TxK PC's way: raw input on a
// message-only window of a thread of ours; ~0 ms queued + ~7 to the next claw update); mouse_log = 1: once a second
// while the mouse moves, how late its input was ("mouse lag:" lines in t4k_autostart.log).
enum MouseRoute { kRouteWindow, kRouteClaw, kRouteThread };
int g_mouse_route = kRouteClaw;
bool g_mouse_log = false;
const char* const kRouteNames[] = {"window", "claw", "thread"};
void ReadTestSettings() {
  wchar_t path[MAX_PATH];
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  if (wchar_t* slash = wcsrchr(path, L'\\')) wcscpy(slash + 1, L"t4k_helper_test.txt");
  FILE* f = _wfopen(path, L"r");
  if (!f) { Log("spinner / mouse: route %s\n", kRouteNames[g_mouse_route]); return; }
  char line[256];
  while (std::fgets(line, sizeof(line), f)) {
    char key[64] = {}, text[64] = {};
    if (std::sscanf(line, " %63[a-z0-9_] = %63[a-z0-9.-]", key, text) != 2) continue;
    if (std::strcmp(key, "mouse_route") == 0)
      for (int r = 0; r < 3; ++r)
        if (std::strcmp(text, kRouteNames[r]) == 0) g_mouse_route = r;
    if (std::strcmp(key, "mouse_log") == 0) g_mouse_log = std::atof(text) != 0;
  }
  std::fclose(f);
  Log("t4k_helper_test.txt: mouse route %s, mouse log %s\n", kRouteNames[g_mouse_route], g_mouse_log ? "on" : "off");
}

// Mouse lag figures (mouse_log): per second, the events taken, how long each had waited in the queue (now - its
// message time, ms), how long from taking the first counts to the claw update that used them, and the game window's
// messages (all / WM_INPUT handed to it by the game / WM_MOUSEMOVE).
struct LagStats {
  CRITICAL_SECTION cs;
  LONG events = 0, queue_sum = 0, queue_max = 0, msgs = 0, game_inputs = 0, moves = 0, claw_drained = 0;
  double take_sum = 0, take_max = 0;
  LONG uses = 0, counts = 0;
  double first_take = -1;   // (ms) the first counts since the last claw update
};
LagStats g_lag;
double NowMs() {
  static LARGE_INTEGER f{};
  if (!f.QuadPart) QueryPerformanceFrequency(&f);
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return double(t.QuadPart) * 1000.0 / double(f.QuadPart);
}
void LagTaken(DWORD message_time) {
  if (!g_mouse_log) return;
  const LONG age = LONG(GetTickCount() - message_time);
  EnterCriticalSection(&g_lag.cs);
  ++g_lag.events;
  g_lag.queue_sum += age;
  if (age > g_lag.queue_max) g_lag.queue_max = age;
  if (g_lag.first_take < 0) g_lag.first_take = NowMs();
  LeaveCriticalSection(&g_lag.cs);
}
void LagUsed(LONG dx) {   // a claw update (game thread)
  if (!g_mouse_log) return;
  static double next = 0;
  const double now = NowMs();
  EnterCriticalSection(&g_lag.cs);
  if (dx && g_lag.first_take >= 0) {
    const double d = now - g_lag.first_take;
    g_lag.take_sum += d;
    if (d > g_lag.take_max) g_lag.take_max = d;
    ++g_lag.uses;
    g_lag.counts += dx < 0 ? -dx : dx;
  }
  g_lag.first_take = -1;
  if (now >= next) {
    next = now + 1000;
    if (g_lag.events)
      Log("mouse lag %.1f s (%s): %ld events, %ld counts, queued avg %.1f max %ld ms; taken -> claw avg %.1f max %.1f ms "
          "(%ld updates with counts); window msgs %ld (WM_INPUT by the game %ld, WM_MOUSEMOVE %ld), claw took %ld\n",
          now / 1000.0, kRouteNames[g_mouse_route], g_lag.events, g_lag.counts, double(g_lag.queue_sum) / g_lag.events,
          g_lag.queue_max, g_lag.uses ? g_lag.take_sum / g_lag.uses : 0.0, g_lag.take_max, g_lag.uses, g_lag.msgs,
          g_lag.game_inputs, g_lag.moves, g_lag.claw_drained);
    g_lag.events = g_lag.queue_sum = g_lag.queue_max = g_lag.msgs = g_lag.game_inputs = g_lag.moves = 0;
    g_lag.claw_drained = g_lag.uses = g_lag.counts = 0;
    g_lag.take_sum = g_lag.take_max = 0;
  }
  LeaveCriticalSection(&g_lag.cs);
}
void DrainWindowInput();   // (route claw)

// ---- The ending nobody could leave (2026-12-26; known among Tempest players: finish level 100 and the game has to be
// closed). Finishing level 100 sets [game + 0x20e8]; the next update turns that into the ending: screen flags
// [game + 0x212c] = 0x42. Its two pages ([game + 0x20e4]: the bonus, then the thanks and "PRESS START TO RETURN TO
// TITLE PAGE") are drawn by one routine (0x4443f0 in both builds), whose only input code turns the page on A / Enter.
// The routine that leaves a finished game for the title (0x444ea0: the game over screen's) runs only under flag 0x10,
// which 0x42 has not; pause and quit are refused under 0x40 too; and the pad's Start button is not read anywhere in
// the game (its "Start" is A). So nothing leaves. Now the ending's draw call goes through EndingStub: A / Enter on the
// page that says so, or the pad's Start on either page, runs the game over screen's own way out (its tail: the title
// music, the score sent, the title) - on the same conditions as the game's page turn (nothing held over, Steam idle).
// Game buttons ([game + 0x2340] pressed, + 0x2348 held): A 1, B 2, X 4, Y 8, LB 0x10 (pause), RB 0x20.
constexpr int kGamePressed = 0x2340, kGameHeld = 0x2348, kGameKey = 0x234c, kGameEndPage = 0x20e4, kGameDone = 0x20e8;
constexpr int kGameFlags = 0x212c, kGameHeldOver = 0x1145c;
uintptr_t g_ending_draw = 0;             // the game's ending routine
uintptr_t g_ending_leave = 0;            // the game over screen's way out (esi = game, the caller's esi pushed)
const DWORD* g_ending_steam = nullptr;   // the game's Steam state: 1 = idle (its own test before it leaves)
volatile LONG g_pad_start = 0;           // the pads' Start buttons, as last read (a bit a user)
BYTE* g_test_game_seen = nullptr;

void ReadHelperSettings() {
  wchar_t path[MAX_PATH];
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  if (wchar_t* slash = wcsrchr(path, L'\\')) wcscpy(slash + 1, L"t4k_helper.txt");
  if (FILE* f = _wfopen(path, L"r")) {
    char line[256];
    while (std::fgets(line, sizeof(line), f)) {
      char key[64] = {}, text[64] = {};
      if (std::sscanf(line, " %63[a-z0-9_] = %63[a-z0-9.-]", key, text) != 2) continue;
      const double v = std::atof(text);
      for (int b = 0; b < 5; ++b)
        if (std::strcmp(key, kButtonKeys[b]) == 0)
          for (int a = 0; a < 6; ++a)
            if (std::strcmp(text, kActionNames[a]) == 0) g_mouse_action[b] = a;
      if (std::strcmp(key, "skip_intro") == 0) g_skip_intro = v != 0;
      if (std::strcmp(key, "camera") == 0) g_close_camera = v != 0;
      if (std::strcmp(key, "music_wav") == 0) g_music_wav = v != 0;
      if (std::strcmp(key, "soundtrack") == 0)
        for (int t = 0; t < 3; ++t)
          if (std::strcmp(text, kSoundtracks[t]) == 0) g_soundtrack = t;
      if (std::strcmp(key, "mouse") == 0) g_mouse_rate = std::max(0.0, std::min(5.0, v));
      if (std::strcmp(key, "mouse_reverse") == 0) g_mouse_reverse = v != 0;
      if (std::strcmp(key, "mouse_top_speed") == 0) g_mouse_top_speed = std::max(0.0, std::min(1000.0, v));
    }
    std::fclose(f);
  }
  if (g_mouse_top_speed > 0)
    Log("spinner / mouse: %.2fx%s, top speed %.0f lanes/s\n", g_mouse_rate, g_mouse_reverse ? ", reversed" : "",
        g_mouse_top_speed);
  else
    Log("spinner / mouse: %.2fx%s, uncapped\n", g_mouse_rate, g_mouse_reverse ? ", reversed" : "");
  Log("mouse buttons: left %s, right %s, middle %s, side %s / %s; Atari video %s\n", kActionNames[g_mouse_action[0]],
      kActionNames[g_mouse_action[1]], kActionNames[g_mouse_action[2]], kActionNames[g_mouse_action[3]],
      kActionNames[g_mouse_action[4]], g_skip_intro ? "skipped" : "shown");
}

// ---- THE MUSIC (2027-01-01, the museum's issue #35: "lower quality"). The game has every track twice: xWMA at 48
// kbit/s (Assets\\Sounds\\Tracks_xwma, both builds: nothing above 13 kHz, little of the stereo above 4) and ADPCM WAVs at
// 385 (Tracks_adpcm, the Win7-8 build's folder alone). Both builds can play both: at the start (0x4835d4) the first
// track is tried as xWMA, and when that can't be opened or played all of them are read as WAVs. So its opens are
// answered: xWMA "not there", the WAVs from whichever build has them. Nothing on the disk changes. Only when every xWMA
// track has its WAV.
// THE SOUNDTRACKS: the game has three, and a switch nothing tells of: Y on the level select (0x43d548; not in play) steps [game + 0x20ec] through
// 0 its own, 1 the MOD versions, 2 TxK's (11 of its tracks in turn, a new one every 8 levels). It is 0 at every start:
// the constructor's number is ours instead (PatchSoundtrack).
std::wstring g_wav_dir;   // (with a \\ at its end; empty: the game's own way)
using CreateFile2Fn = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, DWORD, void*);
decltype(&CreateFileW) g_real_create_file = nullptr;
CreateFile2Fn g_real_create_file2 = nullptr;

// A track's file: what to open instead (false: not there).
bool MusicPath(LPCWSTR& path, std::wstring& ours) {
  static const wchar_t kXwma[] = L"assets\\sounds\\tracks_xwma\\", kWav[] = L"assets\\sounds\\tracks_adpcm\\";
  if (!path || g_wav_dir.empty()) return true;
  if (_wcsnicmp(path, kXwma, std::size(kXwma) - 1) == 0) return false;
  if (_wcsnicmp(path, kWav, std::size(kWav) - 1) == 0) {
    ours = g_wav_dir + (path + std::size(kWav) - 1);
    path = ours.c_str();
  }
  return true;
}
HANDLE WINAPI HookCreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD how, DWORD flags,
                              HANDLE like) {
  std::wstring ours;
  if (!MusicPath(path, ours)) { SetLastError(ERROR_FILE_NOT_FOUND); return INVALID_HANDLE_VALUE; }
  return g_real_create_file(path, access, share, sa, how, flags, like);
}
HANDLE WINAPI HookCreateFile2(LPCWSTR path, DWORD access, DWORD share, DWORD how, void* ex) {
  std::wstring ours;
  if (!MusicPath(path, ours)) { SetLastError(ERROR_FILE_NOT_FOUND); return INVALID_HANDLE_VALUE; }
  return g_real_create_file2(path, access, share, how, ex);
}

void HookMusic() {
  if (!g_music_wav) { Log("music: as the game picks it\n"); return; }
  wchar_t exe[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (wchar_t* slash = wcsrchr(exe, L'\\')) slash[1] = 0;
  const std::wstring here = std::wstring(exe) + L"Assets\\Sounds\\";
  for (const std::wstring& dir : {here + L"Tracks_adpcm\\", std::wstring(exe) + L"..\\Win7-8\\Assets\\Sounds\\Tracks_adpcm\\"}) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((here + L"Tracks_xwma\\*.xwma").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;   // (none: the game plays its WAVs by itself)
    int tracks = 0, missing = 0;
    do {
      std::wstring name = fd.cFileName;
      name.replace(name.size() - 5, 5, L".wav");
      ++tracks;
      if (GetFileAttributesW((dir + name).c_str()) == INVALID_FILE_ATTRIBUTES) ++missing;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (missing) continue;
    g_wav_dir = dir;
    Log("music: %d tracks as WAVs (%ls)\n", tracks, dir.c_str());
    break;
  }
  if (g_wav_dir.empty()) { Log("music: no full set of WAVs - as the game picks it\n"); return; }
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
    if (!imp->OriginalFirstThunk) continue;
    auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
    auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
    for (; names->u1.AddressOfData; ++names, ++slots) {
      if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
      const char* fn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name;
      ULONG_PTR hook = 0;
      if (std::strcmp(fn, "CreateFileW") == 0) {
        g_real_create_file = reinterpret_cast<decltype(&CreateFileW)>(slots->u1.Function);
        hook = reinterpret_cast<ULONG_PTR>(&HookCreateFileW);
      } else if (std::strcmp(fn, "CreateFile2") == 0) {
        g_real_create_file2 = reinterpret_cast<CreateFile2Fn>(slots->u1.Function);
        hook = reinterpret_cast<ULONG_PTR>(&HookCreateFile2);
      } else {
        continue;
      }
      DWORD old = 0;
      VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE, &old);
      slots->u1.Function = hook;
      VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), old, &old);
    }
  }
}

DWORD g_track_at = 0;   // the game's track playing (0x5e04 in Win10; not the same in Win7-8): read from its code

void PatchSoundtrack() {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  auto* text = base + IMAGE_FIRST_SECTION(nt)->VirtualAddress;
  const size_t size = IMAGE_FIRST_SECTION(nt)->Misc.VirtualSize;
  static const BYTE kSet[10] = {0xC7, 0x86, 0xEC, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};   // mov [esi+0x20ec],0
  BYTE* site = nullptr;
  int sites = 0;
  for (size_t i = 0; i + 13 <= size; ++i) {
    const BYTE* p = text + i;
    if (std::memcmp(p, kSet, sizeof(kSet)) == 0) { site = text + i; ++sites; }
    // add edi,[edx*4+table] ; cmp [esi+track],edi (0x43c42e)
    if (p[0] == 0x03 && p[1] == 0x3C && p[2] == 0x95 && p[7] == 0x39 && p[8] == 0xBE) std::memcpy(&g_track_at, p + 9, 4);
  }
  if (sites != 1) { Log("soundtrack: %d places found - not patched\n", sites); return; }
  DWORD old = 0;
  VirtualProtect(site, sizeof(kSet), PAGE_EXECUTE_READWRITE, &old);
  std::memcpy(site + 6, &g_soundtrack, 4);
  VirtualProtect(site, sizeof(kSet), old, &old);
  FlushInstructionCache(GetCurrentProcess(), site, sizeof(kSet));
  Log("soundtrack: %s, Y swaps on the level select\n", kSoundtracks[g_soundtrack]);
}

// ---- THE LEVEL SELECT'S LINE FOR Y (owner 2027-01-01: "Change Music on Y ... the game's font"). The game tells of its
// Y nowhere. Its level select is drawn by one call (0x442553); ours is drawn right after it by the game's own text
// routine, set up as its "PRESS X TO CHANGE MODE" (0x442dd7): place, size and colour are fields of its text object,
// '=' is its X button's glyph and '>' its Y's, a translation is narrowed to the English line's width, [game + 0x10] = the language.
// The three routines are read from the calls that line makes (the same block three times in the level select's code).
constexpr int kGameText = 0x7bc0, kTextX = 0x3ee8, kTextY = 0x3ef0, kTextW = 0x3f00, kTextH = 0x3f04, kTextColour = 0x3f38;
constexpr int kTextEnd = 0x3f48;
uintptr_t g_select_draw = 0, g_text_convert = 0, g_text_width = 0, g_text_draw = 0;

// (the game's calling conventions: the object in ecx, unused places on the stack, the width back in xmm0)
__declspec(noinline) void GameTextConvert(const char* utf8, char* to) {
  __asm {
    push to
    push 0
    push utf8
    call dword ptr [g_text_convert]
  }
}
__declspec(noinline) float GameTextWidth(void* text, const char* s) {
  float w = 0;
  __asm {
    push 0
    push s
    mov ecx, text
    call dword ptr [g_text_width]
    movss w, xmm0
  }
  return w;
}
__declspec(noinline) void GameTextDraw(void* text, const char* s) {
  __asm {
    push 0
    push 0
    push s
    mov ecx, text
    call dword ptr [g_text_draw]
  }
}

extern "C" void __cdecl SelectLineC(BYTE* game) {
  // (the game's six languages, in its order, worded as its own line)
  static const char* const kLine[6] = {
      "~9999PRESS ~9909>~9999 TO CHANGE MUSIC",
      "~9999APPUYER SUR ~9909>~9999 POUR CHANGER LA MUSIQUE",
      "~9999PREMI ~9909>~9999 PER CAMBIARE MUSICA",
      "~9999ZUM \xC3\x84NDERN DER MUSIK AUF ~9909>~9999 DR\xC3\x9C" "CKEN",
      "~9999PULSA ~9909>~9999 PARA CAMBIAR M\xC3\x9ASICA",
      "~9999DRUK OP ~9909>~9999 OM MUZIEK TE WIJZIGEN"};
  BYTE* text = game + kGameText;
  BYTE was[kTextEnd - kTextX];
  std::memcpy(was, text + kTextX, sizeof(was));
  int language;
  std::memcpy(&language, game + 0x10, 4);
  if (language < 0 || language > 5) language = 0;
  const double x = -0.1, y = 1.9;   // (the bottom row, between its two: free on every level)
  float w = 0.26f;
  const float h = 0.34f;
  DWORD colour;
  std::memcpy(&colour, game + 0x10428, 4);
  colour |= 0xff;
  std::memcpy(text + kTextX, &x, 8);
  std::memcpy(text + kTextY, &y, 8);
  std::memcpy(text + kTextW, &w, 4);
  std::memcpy(text + kTextH, &h, 4);
  std::memcpy(text + kTextColour, &colour, 4);
  char ours[256] = {};
  GameTextConvert(kLine[language], ours);
  char english[256] = {};
  GameTextConvert(kLine[0], english);
  const float full = GameTextWidth(text, english), now = GameTextWidth(text, ours);
  if (now > 0) w *= full / now;
  std::memcpy(text + kTextW, &w, 4);
  GameTextDraw(text, ours);
  std::memcpy(text + kTextX, was, sizeof(was));
}

// In place of the game's call of its level select's drawing (ecx = game, nothing on the stack).
__declspec(naked) void SelectStub() {
  __asm {
    push ecx
    call dword ptr [g_select_draw]
    call SelectLineC
    add esp, 4
    ret
  }
}

void PatchSelectLine() {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  auto* text = base + IMAGE_FIRST_SECTION(nt)->VirtualAddress;
  const size_t size = IMAGE_FIRST_SECTION(nt)->Misc.VirtualSize;
  // test byte [edi+0x212c],8 ; je +7 ; mov ecx,edi ; call the level select's drawing
  static const BYTE kCall[12] = {0xF6, 0x87, 0x2C, 0x21, 0x00, 0x00, 0x08, 0x74, 0x07, 0x8B, 0xCF, 0xE8};
  // one line of it: convert, the English width, its own, narrowed, drawn (-1: any byte; the calls at 18, 43, 61 and the end)
  static const int kLineCode[] = {
      0x8D, 0x85, -1, -1, -1, -1, 0x50, 0x8B, 0x43, 0x10, 0x51, 0xFF, 0x34, 0x85, -1, -1, -1, -1, 0xE8, -1, -1, -1, -1,
      0xF3, 0x0F, 0x10, 0x87, 0x00, 0x3F, 0x00, 0x00, 0x51, 0x56, 0x8B, 0xCF, 0xF3, 0x0F, 0x11, 0x85, -1, -1, -1, -1,
      0xE8, -1, -1, -1, -1, 0x51, 0x8D, 0x85, -1, -1, -1, -1, 0x8B, 0xCF, 0x50, 0x0F, 0x28, 0xF8, 0xE8, -1, -1, -1, -1,
      0xF3, 0x0F, 0x5E, 0xF8, 0x83, 0xEC, 0x08, 0x8D, 0x85, -1, -1, -1, -1, 0x8B, 0xCF, 0x50, 0xF3, 0x0F, 0x59, 0xBD,
      -1, -1, -1, -1, 0xF3, 0x0F, 0x11, 0xBF, 0x00, 0x3F, 0x00, 0x00, 0xE8, -1, -1, -1, -1};
  constexpr size_t kLen = sizeof(kLineCode) / sizeof(kLineCode[0]);
  const auto target = [](const BYTE* call) {
    int32_t rel;
    std::memcpy(&rel, call + 1, 4);
    return uintptr_t(call + 5) + rel;
  };
  BYTE* site = nullptr;
  int sites = 0, lines = 0;
  bool same = true;
  for (size_t i = 0; i + kLen + 16 <= size; ++i) {
    const BYTE* p = text + i;
    if (std::memcmp(p, kCall, sizeof(kCall)) == 0) { site = text + i + 11; ++sites; }
    size_t k = 0;
    while (k < kLen && (kLineCode[k] < 0 || p[k] == BYTE(kLineCode[k]))) ++k;
    if (k < kLen) continue;
    const uintptr_t convert = target(p + 18), width = target(p + 43), width2 = target(p + 61), draw = target(p + kLen - 5);
    if (lines++ && (convert != g_text_convert || width != g_text_width || draw != g_text_draw)) same = false;
    if (width != width2) same = false;
    g_text_convert = convert, g_text_width = width, g_text_draw = draw;
  }
  if (sites != 1 || lines == 0 || !same) {
    Log("the level select's line: %d calls, %d lines found - not drawn\n", sites, lines);
    return;
  }
  g_select_draw = target(site);
  const int32_t rel = int32_t(reinterpret_cast<uintptr_t>(&SelectStub) - uintptr_t(site + 5));
  DWORD old = 0;
  VirtualProtect(site + 1, 4, PAGE_EXECUTE_READWRITE, &old);
  std::memcpy(site + 1, &rel, 4);
  VirtualProtect(site + 1, 4, old, &old);
  FlushInstructionCache(GetCurrentProcess(), site + 1, 4);
  Log("the level select's line: on\n");
}

// (the log: the soundtrack and the track playing, once a frame of play)
void LogMusic(const BYTE* game) {
  static int was_set = -1, was_track = -1;
  int set, track = -1;
  std::memcpy(&set, game + 0x20ec, 4);
  if (g_track_at > 0 && g_track_at < 0x10000) std::memcpy(&track, game + g_track_at, 4);
  if (set == was_set && track == was_track) return;
  was_set = set, was_track = track;
  Log("music: %s, track %d (%.1f s)\n", set >= 0 && set < 3 ? kSoundtracks[set] : "?", track + 1, Seconds());
}

// ---- The camera (2026-12-31; owner: "pulled too far back in this game compared to the other Tempests ... TxK has a
// more dynamic, close camera that follows the claw"). The game's own code, the same in both builds. In play the eye is
// (0x43f1e2) x = claw x / 2 x the level's follow (record + 0xa4) x [game + 0x108b4], y alike (+ 0xa8), z = claw z - 0.45.
// TxK (its PC beta, 0x4339eb) has the same sum with the same numbers a level, but no [+ 0x108b4], and stands 0.15 back.
// And the pass that draws the web and all on it steps back 1.0 more (0x43fcaa: eye z - 1), TxK's (0x4340fc) does not.
// Eye to rim 3.65 against TxK's 2.35: level 1's web 34% of the screen's width, TxK's 53% (measured, both 45 degrees).
// T4K's extra factor starts a level at 0.9 and sinks 0.01 a frame to 0.2, so the camera all but stops following; only
// the claw's death ([+ 0x108ab]) takes it back up to 1. Close camera: the factor reads as 1 throughout (CameraStub, at
// its one use) and the distance is TxK's (the three places that make z read our number; the pass's step back is 0).
// RB swaps the two in play (owner), gliding over kCamSwap seconds (g_cam_mix: 0 the game's own, 1 close); camera = 0 / 1
// is the one the game starts with. At 0 every number is the game's own: factor x 1 + 0, its 0.45, its 1.0, no shift. The
// game reads RB (0x20) nowhere in play, but its menus take it as "right": only live play (screen flags 0; 1 = paused)
// counts. Bonus rounds have their own camera (0x441690) and never come here. Tests: T4K_CAM_FOLLOW=<0.2 .. 1>, T4K_CAM_BACK=<distance>, T4K_CAM_PASS=<step back> in
// place of 1, 0.15 and 0.
float g_cam_scale = 1, g_cam_base = 0;   // factor = the game's x scale + base (close: its 0.2 .. 1 -> follow .. 1)
double g_cam_back = 0.45, g_cam_pass = 1;
struct CamNumbers { double scale, base, back, pass; };
CamNumbers g_cam_far = {1, 0, 0.45, 1}, g_cam_close = {0, 1, 0.15, 0};   // (far's distances: read from the game)
constexpr double kCamSwap = 0.4;
double g_cam_mix = 0;
void SetCamMix(double mix) {
  g_cam_mix = mix;
  const double m = mix * mix * (3 - 2 * mix);   // (eased at both ends; exactly 0 and 1 there)
  const auto at = [m](double a, double b) { return m <= 0 ? a : m >= 1 ? b : a + (b - a) * m; };
  g_cam_scale = float(at(g_cam_far.scale, g_cam_close.scale));
  g_cam_base = float(at(g_cam_far.base, g_cam_close.base));
  g_cam_back = at(g_cam_far.back, g_cam_close.back);
  g_cam_pass = at(g_cam_far.pass, g_cam_close.pass);
}
// Once a frame of play: RB pressed swaps the camera; the glide between the two.
void CameraSwap(const BYTE* game, double dt) {
  static bool was = false;
  DWORD held, flags;
  std::memcpy(&held, game + kGameHeld, 4);
  std::memcpy(&flags, game + kGameFlags, 4);
  const bool rb = (held & 0x20) != 0;
  if (rb && !was && flags == 0) {
    g_close_camera = !g_close_camera;
    Log("camera: RB, %s (%.1f s)\n", g_close_camera ? "close" : "the game's own", Seconds());
  }
  was = rb;
  const double goal = g_close_camera ? 1 : 0, step = dt / kCamSwap;
  if (g_cam_mix != goal)
    SetCamMix(goal > g_cam_mix ? std::min(goal, g_cam_mix + step) : std::max(goal, g_cam_mix - step));
}
uintptr_t g_camera_return = 0;
__declspec(naked) void CameraStub() {   // in place of movss xmm2,[edi+0x108b4]
  __asm {
    movss xmm2, dword ptr [edi + 0x108b4]
    mulss xmm2, dword ptr [g_cam_scale]
    addss xmm2, dword ptr [g_cam_base]
    jmp dword ptr [g_camera_return]
  }
}
// Keep the claw in view (as the TxK PC beta's helper: 5% from the edge, soft, gliding). That close, the claw left the
// screen on 15 of the 100 webs (all worked out with the game's own web builder, 0x47f680; 36 the worst). Once a
// frame, the eye just made (0x43f46a, before the look target is made from it), the claw's span on the web is projected
// as the game draws it: look-at from the eye to eye x record (+ 0xac / + 0xb0), 6 ahead; the monitor's eye 2 further
// back; 45 degrees high x [game + 0x102d4]. The eye moves by just enough. The game makes a new eye every frame, so
// nothing of ours has to be taken out again.
// The claw: [game + 0x61b0], position (a double, lanes) + 0x28: it spans the web's rim from that vertex to the next; it
// stands proud of the rim (1.2 x out from the web's centre, 0.2 of a lane past each side: measured on TxK's, the same
// claw), and its tip 0.75 of a lane straight out from the lane's middle, whichever side it is on (on a flat web - level
// 59's plank - the centre is on the rim itself, and 1.2 x out missed the tip). The rim: doubles x, y, z at
// [game + 0x6490]. The eye stands 0.35 before the claw's own depth, jumps included.
constexpr int kGameClaw = 0x61b0, kGameRim = 0x6490, kClawState = 0x104, kClawZ = 0x38;
constexpr double kClawOut = 1.2, kClawSpread = 0.2, kClawTip = 0.75, kSoftZone = 0.2, kGlide = 0.35, kMonitorBack = 2.0;
double g_cam_margin = 0.05;   // of the screen at each edge; 0 = off (test: T4K_CAM_MARGIN)
double g_cam_glide[2] = {0, 0};
uintptr_t g_eye_return = 0;

// The claw's span on the rim, 5 points (x, y); false when it is not on a web (dying, flying in or away).
bool ClawSpan(const BYTE* game, double pts[5][2]) {
  const BYTE* claw = *reinterpret_cast<const BYTE* const*>(game + kGameClaw);
  const BYTE* rec = *reinterpret_cast<const BYTE* const*>(game + kGameWeb);
  if (!claw || !rec || *reinterpret_cast<const int*>(claw + kClawState) == 3) return false;
  const double z = *reinterpret_cast<const double*>(claw + kClawZ), pos = *reinterpret_cast<const double*>(claw + kClawPos);
  const int n = *reinterpret_cast<const int*>(rec);
  if (!(z > -4 && z < -0.8) || n < 3 || n > 35 || !(pos > -1000 && pos < 1000)) return false;
  const auto rim = [&](int k, int axis) {
    return *reinterpret_cast<const double*>(game + kGameRim + 24 * (((k % n) + n) % n) + 8 * axis);
  };
  const int i = int(std::floor(pos));
  const double f = pos - i;
  double mid[2], lane[2];
  for (int a = 0; a < 2; ++a) {
    double c = 0;
    for (int k = 0; k < n; ++k) c += rim(k, a) / n;
    const double p0 = rim(i, a) + (rim(i + 1, a) - rim(i, a)) * f;
    const double p1 = rim(i + 1, a) + (rim(i + 2, a) - rim(i + 1, a)) * f;
    const double side = (p1 - p0) * kClawSpread, ends[3] = {p0 - side, (p0 + p1) / 2, p1 + side};
    for (int s = 0; s < 3; ++s) {
      pts[s][a] = c + (ends[s] - c) * kClawOut;
      if (!(std::fabs(pts[s][a]) < 100)) return false;
    }
    mid[a] = ends[1];
    lane[a] = p1 - p0;
  }
  for (int s = 0; s < 2; ++s) {
    pts[3 + s][0] = mid[0] + (s ? -lane[1] : lane[1]) * kClawTip;
    pts[3 + s][1] = mid[1] + (s ? lane[0] : -lane[0]) * kClawTip;
  }
  return true;
}

extern "C" void __cdecl KeepClawC(BYTE* game) {
  __try {
    auto* eye = reinterpret_cast<float*>(game + 0x108b8);
    const double bx[2] = {eye[0], eye[1]};
    static LARGE_INTEGER last{}, freq{};
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    const double dt = last.QuadPart ? std::min(0.1, double(now.QuadPart - last.QuadPart) / double(freq.QuadPart)) : 0;
    last = now;
    double pts[5][2], want[2] = {0, 0};
    int w = 0, h = 0;
    if (g_cam_margin > 0 && g_cam_mix > 0 && ClawSpan(game, pts) && ReadScreenSize(&w, &h)) {
      const BYTE* rec = *reinterpret_cast<const BYTE* const*>(game + kGameWeb);
      const double look[2] = {*reinterpret_cast<const float*>(rec + 0xac), *reinterpret_cast<const float*>(rec + 0xb0)};
      const double t = std::tan(*reinterpret_cast<const float*>(game + 0x102d4) * 0.39269908);
      const double scale[2] = {1 / (t * w / h), 1 / t};
      const double depth = g_cam_back + 0.2 + g_cam_pass;   // eye to claw (the game's own 0.2 with ours)
      // Screen position (-1 .. 1) of the span with the eye moved by d.
      const auto span = [&](const double d[2], double lo[2], double hi[2]) {
        const double e[2] = {bx[0] + d[0], bx[1] + d[1]};
        double z[3] = {e[0] * look[0] - e[0], e[1] * look[1] - e[1], 6 + g_cam_pass};
        const double len = std::sqrt(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]);
        for (double& v : z) v /= len;
        const double side = std::sqrt(z[0] * z[0] + z[2] * z[2]);   // (x = across the screen, y = down it)
        const double x[3] = {z[2] / side, 0, -z[0] / side};
        const double y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
        lo[0] = lo[1] = 1e9;
        hi[0] = hi[1] = -1e9;
        for (const auto& p : pts) {
          const double q[3] = {p[0] - e[0], p[1] - e[1], depth};
          const double back = q[0] * z[0] + q[1] * z[1] + q[2] * z[2] + kMonitorBack;
          if (back < 0.1) return false;
          const double sc[2] = {(q[0] * x[0] + q[2] * x[2]) * scale[0] / back,
                                (q[0] * y[0] + q[1] * y[1] + q[2] * y[2]) * scale[1] / back};
          for (int k = 0; k < 2; ++k) { lo[k] = std::min(lo[k], sc[k]); hi[k] = std::max(hi[k], sc[k]); }
        }
        return true;
      };
      const double lim = 1 - 2 * g_cam_margin, lim_in = lim - kSoftZone;
      // Squeezed softly towards the line once inside the zone: no kink where it starts, never past the line.
      const auto squeeze = [&](double v) { return lim_in + kSoftZone * std::tanh((v - lim_in) / kSoftZone); };
      double lo0[2], hi0[2], d[2] = {0, 0};
      if (span(d, lo0, hi0)) {
        // 1 = the far edge (right / bottom) is held, -1 the near one, 2 = the middle (a claw wider than the screen: the
        // lane across the gap of a closed web whose ends don't meet, levels 55, 57 and 59)
        int edge[2] = {0, 0};
        double goal[2] = {0, 0};
        for (int k = 0; k < 2; ++k) {
          if (hi0[k] - lo0[k] > 2 * lim) edge[k] = 2;
          else if (hi0[k] > lim_in && hi0[k] >= -lo0[k]) { edge[k] = 1; goal[k] = squeeze(hi0[k]); }
          else if (lo0[k] < -lim_in) { edge[k] = -1; goal[k] = -squeeze(-lo0[k]); }
        }
        for (int iter = 0; iter < 5 && (edge[0] || edge[1]); ++iter) {   // (Newton steps, the rate measured each time)
          for (int k = 0; k < 2; ++k) {
            if (!edge[k]) continue;
            double lo[2], hi[2], lo2[2], hi2[2], d2[2] = {d[0], d[1]};
            d2[k] += 0.01;
            if (!span(d, lo, hi) || !span(d2, lo2, hi2)) break;
            const auto held = [&](const double* l, const double* r) {
              return edge[k] == 2 ? (l[k] + r[k]) / 2 : edge[k] > 0 ? r[k] : l[k];
            };
            const double at = held(lo, hi), rate = (held(lo2, hi2) - at) / 0.01;
            if (std::fabs(rate) > 1e-3) d[k] += (goal[k] - at) / rate;
          }
        }
        for (int k = 0; k < 2; ++k) want[k] = std::max(-3.0, std::min(3.0, d[k]));
      }
      if (g_test_pad) {   // (test: twice a second, where the claw is on screen without and with the shift)
        static double next = 0;
        double lo[2], hi[2];
        if (Seconds() >= next && span(g_cam_glide, lo, hi)) {
          next = Seconds() + 0.5;
          Log("%.2f s: claw on screen x %.2f .. %.2f, y %.2f .. %.2f (unshifted x %.2f .. %.2f, y %.2f .. %.2f), "
              "web %d\n", Seconds(), lo[0], hi[0], lo[1], hi[1], lo0[0], hi0[0], lo0[1], hi0[1],
              *reinterpret_cast<const int*>(game + 0x6470) + 1);
        }
      }
    }
    const double blend = 1 - std::exp(-dt / kGlide);
    for (int k = 0; k < 2; ++k) {
      g_cam_glide[k] += (want[k] - g_cam_glide[k]) * blend;
      if (g_cam_mix > 0) eye[k] = float(bx[k] + g_cam_glide[k] * std::min(1.0, g_cam_mix));
    }
    LogMusic(game);
    CameraSwap(game, dt);   // (last: this frame's eye was made with the numbers as they were)
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

// In place of mov eax,[edi+0x6474] where the look target is made (edi = game; ebx = 0: the frame's first pass, the
// only one that made a new eye). Keeps every register, as ClawStub.
__declspec(naked) void EyeStub() {
  __asm {
    test ebx, ebx
    jnz done
    pushad
    sub esp, 128
    movdqu xmmword ptr [esp], xmm0
    movdqu xmmword ptr [esp + 16], xmm1
    movdqu xmmword ptr [esp + 32], xmm2
    movdqu xmmword ptr [esp + 48], xmm3
    movdqu xmmword ptr [esp + 64], xmm4
    movdqu xmmword ptr [esp + 80], xmm5
    movdqu xmmword ptr [esp + 96], xmm6
    movdqu xmmword ptr [esp + 112], xmm7
    push edi
    call KeepClawC
    add esp, 4
    movdqu xmm0, xmmword ptr [esp]
    movdqu xmm1, xmmword ptr [esp + 16]
    movdqu xmm2, xmmword ptr [esp + 32]
    movdqu xmm3, xmmword ptr [esp + 48]
    movdqu xmm4, xmmword ptr [esp + 64]
    movdqu xmm5, xmmword ptr [esp + 80]
    movdqu xmm6, xmmword ptr [esp + 96]
    movdqu xmm7, xmmword ptr [esp + 112]
    add esp, 128
    popad
  done:
    mov eax, dword ptr [edi + 0x6474]
    jmp dword ptr [g_eye_return]
  }
}
void PatchCamera() {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  const uintptr_t lo = uintptr_t(base), hi = lo + nt->OptionalHeader.SizeOfImage;
  auto* sec = IMAGE_FIRST_SECTION(nt);
  BYTE* text = nullptr;
  size_t size = 0;
  for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
    if (std::memcmp(sec[i].Name, ".text", 6) == 0) { text = base + sec[i].VirtualAddress; size = sec[i].Misc.VirtualSize; }
  if (!text) return;
  // movss xmm2,[edi+0x108b4] ; movss xmm0,[eax+0xa4]
  static const BYTE kFactor[16] = {0xF3, 0x0F, 0x10, 0x97, 0xB4, 0x08, 0x01, 0x00,
                                   0xF3, 0x0F, 0x10, 0x80, 0xA4, 0x00, 0x00, 0x00};
  // movss xmm0,[edi+0x108c0] ; cvtps2pd xmm0,xmm0 ; subsd xmm0,[1.0]
  static const BYTE kPass[15] = {0xF3, 0x0F, 0x10, 0x87, 0xC0, 0x08, 0x01, 0x00, 0x0F, 0x5A, 0xC0,
                                 0xF2, 0x0F, 0x5C, 0x05};
  // mov eax,[edi+0x6474] ; movss xmm0,[eax+0xac]
  static const BYTE kLook[14] = {0x8B, 0x87, 0x74, 0x64, 0x00, 0x00, 0xF3, 0x0F, 0x10, 0x80, 0xAC, 0x00, 0x00, 0x00};
  BYTE* site = nullptr;
  BYTE* look = nullptr;
  BYTE* back[3] = {};
  BYTE* pass = nullptr;
  int sites = 0, backs = 0, passes = 0, looks = 0;
  for (size_t i = 0; i + 19 <= size; ++i) {
    BYTE* p = text + i;
    if (std::memcmp(p, kFactor, sizeof(kFactor)) == 0) { site = p; ++sites; }
    if (std::memcmp(p, kLook, sizeof(kLook)) == 0) { look = p; ++looks; }
    if (std::memcmp(p, kPass, sizeof(kPass)) == 0) {
      uintptr_t d;
      std::memcpy(&d, p + 15, 4);
      if (d >= lo && d + 8 <= hi && *reinterpret_cast<const double*>(d) == 1.0) { pass = p + 15; ++passes; }
    }
    // movsd xmmN,[claw+0x248] ; subsd xmmN,[0.45]
    if (p[0] == 0xF2 && p[1] == 0x0F && p[2] == 0x10 && (p[3] & 0xC0) == 0x80 && p[4] == 0x48 && p[5] == 0x02 &&
        p[6] == 0 && p[7] == 0 && p[8] == 0xF2 && p[9] == 0x0F && p[10] == 0x5C && (p[11] & 0xC7) == 0x05) {
      uintptr_t d;
      std::memcpy(&d, p + 12, 4);
      if (d < lo || d + 8 > hi || std::fabs(*reinterpret_cast<const double*>(d) - 0.45) > 1e-6) continue;
      if (backs < 3) back[backs] = p + 12;
      ++backs;
    }
  }
  if (sites != 1 || backs != 3 || passes != 1 || looks != 1) {
    Log("camera: follow %d found, distance %d, step back %d, look %d - not patched\n", sites, backs, passes, looks);
    return;
  }
  double follow = 1;
  if (const char* e = std::getenv("T4K_CAM_FOLLOW")) follow = std::max(0.2, std::min(1.0, std::atof(e)));
  if (const char* e = std::getenv("T4K_CAM_BACK")) g_cam_close.back = std::atof(e);
  if (const char* e = std::getenv("T4K_CAM_PASS")) g_cam_close.pass = std::atof(e);
  if (const char* e = std::getenv("T4K_CAM_MARGIN")) g_cam_margin = std::max(0.0, std::min(0.3, std::atof(e)));
  g_cam_close.scale = (1 - follow) / 0.8;
  g_cam_close.base = 1 - (1 - follow) / 0.8;
  const double* own;
  std::memcpy(&own, back[0], 4);
  g_cam_far.back = *own;
  std::memcpy(&own, pass, 4);
  g_cam_far.pass = *own;
  SetCamMix(g_close_camera ? 1 : 0);
  g_camera_return = uintptr_t(site + 8);
  const auto write = [](BYTE* at, const void* what, size_t n) {
    DWORD old = 0;
    VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy(at, what, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
  };
  BYTE jump[8] = {0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90};
  const int32_t rel = int32_t(reinterpret_cast<uintptr_t>(&CameraStub) - uintptr_t(site + 5));
  std::memcpy(jump + 1, &rel, 4);
  write(site, jump, sizeof(jump));
  const double* ours = &g_cam_back;
  for (BYTE* b : back) write(b, &ours, 4);
  const double* step = &g_cam_pass;
  write(pass, &step, 4);
  g_eye_return = uintptr_t(look + 6);
  BYTE jump2[6] = {0xE9, 0, 0, 0, 0, 0x90};
  const int32_t rel2 = int32_t(reinterpret_cast<uintptr_t>(&EyeStub) - uintptr_t(look + 5));
  std::memcpy(jump2 + 1, &rel2, 4);
  write(look, jump2, sizeof(jump2));
  Log("camera: %s, RB swaps (close: follow %.2f at %08x, distance %.2f, step back %.2f, the claw kept %.0f%% from the "
      "edges; the game's own: %.2f, %.2f)\n", g_close_camera ? "close" : "the game's own", follow,
      unsigned(uintptr_t(site)), g_cam_close.back, g_cam_close.pass, g_cam_margin * 100, g_cam_far.back, g_cam_far.pass);
}

// (test: T4K_TEST_WEB) The web builder's table (mov eax,[edx*4+table], one place) filled with one level's record.
void PatchTestWeb() {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  auto* text = base + IMAGE_FIRST_SECTION(nt)->VirtualAddress;
  const size_t size = IMAGE_FIRST_SECTION(nt)->Misc.VirtualSize;
  for (size_t i = 0; i + 14 <= size; ++i) {
    const BYTE* p = text + i;   // mov eax,[edx*4+table] ; mov byte [esi+0x16e0],0
    if (p[0] != 0x8B || p[1] != 0x04 || p[2] != 0x95 || p[7] != 0xC6 || p[8] != 0x86 || p[9] != 0xE0 || p[10] != 0x16)
      continue;
    DWORD** table;
    std::memcpy(&table, p + 3, 4);
    DWORD old = 0;
    VirtualProtect(table, 400, PAGE_READWRITE, &old);
    DWORD* const web = table[g_test_web];
    for (int k = 0; k < 100; ++k) table[k] = web;
    VirtualProtect(table, 400, old, &old);
    Log("test: every web is level %d's\n", g_test_web + 1);
    return;
  }
}

// The lanes to add to this update's claw step. Runs on the game thread, from ClawStub.
extern "C" double __cdecl ClawMouseC(const BYTE* claw) {
  KeepImport();
  static ULONGLONG last = 0;
  const ULONGLONG now = GetTickCount64();
  if (g_mouse_route == kRouteClaw) DrainWindowInput();
  LONG dx = InterlockedExchange(&g_mouse_dx, 0);
  LagUsed(dx);
  {   // (once: which thread runs the claw update / owns the window - route claw needs them the same)
    static bool told = false;
    if (!told && g_game_window) {
      told = true;
      Log("spinner / mouse: claw update on thread %lu, game window's thread %lu\n", GetCurrentThreadId(),
          GetWindowThreadProcessId(g_game_window, nullptr));
    }
  }
  if (g_test_pad) dx += TestMouseDx();
  if (g_test_ending > 0) {   // (test: as finishing level 100 does)
    __try {
      BYTE* game = *reinterpret_cast<BYTE* const*>(claw + kClawGame);
      g_test_game_seen = game;
      if (Seconds() >= g_test_ending) {
        game[kGameDone] = 1;
        g_test_ending = -1;
        Log("test: the game marked finished at %.2f s\n", Seconds());
      }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
  }
  if (now - last > 150) { dx = 0; g_travel = 0; }   // (first update after menus / pause / death)
  last = now;
  if (g_mouse_rate <= 0) return 0;
  double add = 0;
  __try {
    const BYTE* game = *reinterpret_cast<const BYTE* const*>(claw + kClawGame);
    const float factor = *reinterpret_cast<const float*>(game + g_stick_factor_off);
    const float step = *reinterpret_cast<const float*>(game + kGameStep);
    const double sign = (factor < 0 ? -1.0 : 1.0) * (g_mouse_reverse ? -1.0 : 1.0);
    g_travel += double(dx) / 64.0 * g_mouse_rate * sign;
    if (g_mouse_top_speed > 0) {
      g_travel = std::max(-3.0, std::min(3.0, g_travel));
      const double most = g_mouse_top_speed / 60.0 * std::max(0.1, std::min(4.0, double(step)));
      add = std::max(-most, std::min(most, g_travel));
    } else {
      add = g_travel;   // (uncapped)
    }
    if (add != 0)   // (before any wrap below: the way the claw goes)
      *reinterpret_cast<float*>(const_cast<BYTE*>(claw) + kClawFacing) = add > 0 ? 1.f : -1.f;
    const BYTE* web = *reinterpret_cast<const BYTE* const*>(game + kGameWeb);
    const bool closed = (game[kGameClosed] & web[kWebClosedMask]) != 0;
    if (closed) {   // a closed web: wrap round ourselves (the game wraps only while its own velocity points that way,
                    // so with the mouse alone the position went below 0: a negative lane)
      const double pos = *reinterpret_cast<const double*>(claw + kClawPos);
      const double round = double(*reinterpret_cast<const float*>(game + kGameWebEnds)) + 1.0;   // (the game's)
      g_travel -= add;   // (before the wrap: a lap is not travel)
      if (round > 1) {
        if (pos + add < 0) add += round * std::ceil(-(pos + add) / round);
        if (pos + add >= round) add -= round * std::floor((pos + add) / round);
      }
    } else {   // an open web: stop at its ends, and drop what is left
      const double pos = *reinterpret_cast<const double*>(claw + kClawPos);
      const double top = double(*reinterpret_cast<const float*>(game + kGameWebEnds)) - 1.0;
      if (pos + add < 0) { add = std::min(0.0, -pos); g_travel = add; }
      if (pos + add > top) { add = std::max(0.0, top - pos); g_travel = add; }
      g_travel -= add;
    }
    if (g_test_pad) {
      static double next = 0;
      const double pos = *reinterpret_cast<const double*>(claw + kClawPos);
      if (dx || add != 0 || Seconds() >= next) {
        next = Seconds() + 0.5;
        const auto f = [&](int o) { return double(*reinterpret_cast<const float*>(game + o)); };
        Log("%.2f s: claw %.4f, mouse %ld, add %.4f, travel left %.4f, %s web, step %.3f; eye %.3f %.3f %.3f, follow "
            "point %.3f %.3f %.3f, factor %.2f\n", Seconds(), pos, dx, add, g_travel, closed ? "closed" : "open",
            double(step), f(0x108b8), f(0x108bc), f(0x108c0), f(0x2138), f(0x213c), f(0x2140), f(0x108b4));
      }
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    add = 0;
    g_travel = 0;
  }
  return add;
}

// In place of the claw update's "cvtps2pd xmm1, xmm0 / addsd xmm1, [esi+0x28] / movsd [esi+0x28], xmm1": the same,
// plus ClawMouseC's lanes. Keeps every general and xmm register (the game's code around it holds values in them).
__declspec(naked) void ClawStub() {
  __asm {
    cvtps2pd xmm1, xmm0
    pushad
    sub esp, 128
    movdqu xmmword ptr [esp], xmm0
    movdqu xmmword ptr [esp + 16], xmm1
    movdqu xmmword ptr [esp + 32], xmm2
    movdqu xmmword ptr [esp + 48], xmm3
    movdqu xmmword ptr [esp + 64], xmm4
    movdqu xmmword ptr [esp + 80], xmm5
    movdqu xmmword ptr [esp + 96], xmm6
    movdqu xmmword ptr [esp + 112], xmm7
    push esi
    call ClawMouseC
    add esp, 4
    fstp qword ptr [g_claw_add]
    movdqu xmm0, xmmword ptr [esp]
    movdqu xmm1, xmmword ptr [esp + 16]
    movdqu xmm2, xmmword ptr [esp + 32]
    movdqu xmm3, xmmword ptr [esp + 48]
    movdqu xmm4, xmmword ptr [esp + 64]
    movdqu xmm5, xmmword ptr [esp + 80]
    movdqu xmm6, xmmword ptr [esp + 96]
    movdqu xmm7, xmmword ptr [esp + 112]
    add esp, 128
    popad
    addsd xmm1, qword ptr [g_claw_add]
    addsd xmm1, qword ptr [esi + 0x28]
    movsd qword ptr [esi + 0x28], xmm1
    jmp dword ptr [g_claw_return]
  }
}

// Finds the claw step (one place in each build) and the stick factor's offset; patches the step to ClawStub.
void PatchClawStep() {
  if (g_mouse_rate <= 0) { Log("spinner / mouse: off\n"); return; }
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  auto* sec = IMAGE_FIRST_SECTION(nt);
  BYTE* text = nullptr;
  size_t size = 0;
  for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
    if (std::memcmp(sec[i].Name, ".text", 6) == 0) { text = base + sec[i].VirtualAddress; size = sec[i].Misc.VirtualSize; }
  if (!text) return;
  // cvtps2pd xmm1,xmm0 ; addsd xmm1,[esi+0x28] ; movsd [esi+0x28],xmm1 ; call
  static const BYTE kStep[14] = {0x0F, 0x5A, 0xC8, 0xF2, 0x0F, 0x58, 0x4E, 0x28, 0xF2, 0x0F, 0x11, 0x4E, 0x28, 0xE8};
  BYTE* site = nullptr;
  int sites = 0, factors = 0;
  for (size_t i = 0; i + sizeof(kStep) <= size; ++i) {
    const BYTE* p = text + i;
    if (std::memcmp(p, kStep, sizeof(kStep)) == 0) { site = text + i; ++sites; }
    // movss xmm0,[reg+0x21d0] (the stick X) ; mulss xmm0,[reg+factor]
    if (i + 16 <= size && p[0] == 0xF3 && p[1] == 0x0F && p[2] == 0x10 && (p[3] & 0xC0) == 0x80 &&
        p[4] == 0xD0 && p[5] == 0x21 && p[6] == 0 && p[7] == 0 && p[8] == 0xF3 && p[9] == 0x0F && p[10] == 0x59 &&
        (p[11] & 0xC0) == 0x80) {
      std::memcpy(&g_stick_factor_off, p + 12, 4);
      ++factors;
    }
  }
  if (sites != 1 || factors != 1 || g_stick_factor_off <= 0 || g_stick_factor_off > 0x20000) {
    Log("spinner / mouse: claw step %d found, stick factor %d - not patched\n", sites, factors);
    return;
  }
  g_claw_return = uintptr_t(site + 13);
  BYTE patch[13];
  std::memset(patch, 0x90, sizeof(patch));
  patch[0] = 0xE9;
  const int32_t rel = int32_t(reinterpret_cast<uintptr_t>(&ClawStub) - (uintptr_t(site) + 5));
  std::memcpy(patch + 1, &rel, 4);
  DWORD old = 0;
  VirtualProtect(site, sizeof(patch), PAGE_EXECUTE_READWRITE, &old);
  std::memcpy(site, patch, sizeof(patch));
  VirtualProtect(site, sizeof(patch), old, &old);
  FlushInstructionCache(GetCurrentProcess(), site, sizeof(patch));
  Log("spinner / mouse: claw step at %08x, stick factor [game + %x]\n", unsigned(uintptr_t(site)), g_stick_factor_off);
}

// The ending is about to be drawn (the game thread, every frame of it): 1 = leave for the title instead.
extern "C" int __cdecl EndingLeaveC(const BYTE* game) {
  static ULONGLONG last = 0;
  static bool start_was = true;
  const ULONGLONG now = GetTickCount64();
  if (now - last > 500) {   // (a new ending: a Start held since before it is not a press)
    start_was = true;
    Log("the ending: shown at %.1f s\n", Seconds());
  }
  last = now;
  const bool start = g_pad_start != 0;
  bool leave = start && !start_was;
  start_was = start;
  const char* by = "Start";
  __try {
    DWORD pressed, held, page;
    std::memcpy(&pressed, game + kGamePressed, 4);
    std::memcpy(&held, game + kGameHeld, 4);
    std::memcpy(&page, game + kGameEndPage, 4);
    // (as the game's page turn: a press, not one held over from play - that flag clears once nothing is held)
    const bool held_over = game[kGameHeldOver] != 0 && (held & 0x600f) != 0;
    if (!leave && page == 1 && ((pressed & 1) || game[kGameKey]) && !held_over && *g_ending_steam == 1) {
      leave = true;
      by = "A / Enter";
    }
    if (g_test_pad) {
      static double next = 0;
      if (leave || Seconds() >= next) {
        next = Seconds() + 0.5;
        DWORD flags;
        std::memcpy(&flags, game + kGameFlags, 4);
        Log("%.2f s: the ending, page %lu, flags %lx, pressed %lx, held %lx, Steam state %lu\n", Seconds(), page, flags,
            pressed, held, *g_ending_steam);
      }
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
  if (leave) Log("the ending: left for the title by %s at %.1f s\n", by, Seconds());
  return leave ? 1 : 0;
}

// In place of the game's call of its ending routine (thiscall, ecx = game, nothing on the stack).
__declspec(naked) void EndingStub() {
  __asm {
    push ecx
    push ecx
    call EndingLeaveC
    add esp, 4
    pop ecx
    test eax, eax
    jnz to_title
    jmp dword ptr [g_ending_draw]
  to_title:
    push esi   // (the way out ends "pop esi / jmp the title": it returns to our caller)
    mov esi, ecx
    jmp dword ptr [g_ending_leave]
  }
}

// Finds the ending's draw call and the game over screen's way out (one of each in each build) and joins them.
void PatchEnding() {
  if (std::getenv("T4K_TEST_NO_ENDING_FIX")) { Log("the ending: left as the game has it (test)\n"); return; }
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  auto* sec = IMAGE_FIRST_SECTION(nt);
  BYTE* text = nullptr;
  size_t size = 0;
  for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
    if (std::memcmp(sec[i].Name, ".text", 6) == 0) { text = base + sec[i].VirtualAddress; size = sec[i].Misc.VirtualSize; }
  if (!text) return;
  // test byte [edi+0x212c],0x40 ; je +7 ; mov ecx,edi ; call the ending
  static const BYTE kCall[12] = {0xF6, 0x87, 0x2C, 0x21, 0x00, 0x00, 0x40, 0x74, 0x07, 0x8B, 0xCF, 0xE8};
  // cmp [Steam state],1 ; jne ; cmp byte [esi+0x234c],0 ; je +7 ; mov byte [esi+0x23b4],1 ; cmp byte [esi+0x1145c],0 ;
  // jne ; -> the way out (-1: any byte)
  static const int kOut[] = {0x83, 0x3D, -1, -1, -1, -1, 0x01, 0x75, -1, 0x80, 0xBE, 0x4C, 0x23, 0x00, 0x00, 0x00, 0x74,
                             0x07, 0xC6, 0x86, 0xB4, 0x23, 0x00, 0x00, 0x01, 0x80, 0xBE, 0x5C, 0x14, 0x01, 0x00, 0x00,
                             0x75, -1};
  const size_t out_len = sizeof(kOut) / sizeof(kOut[0]);
  BYTE* site = nullptr;
  BYTE* out = nullptr;
  int sites = 0, outs = 0;
  for (size_t i = 0; i + out_len + 16 <= size; ++i) {
    const BYTE* p = text + i;
    if (std::memcmp(p, kCall, sizeof(kCall)) == 0) { site = text + i; ++sites; }
    size_t k = 0;
    while (k < out_len && (kOut[k] < 0 || p[k] == BYTE(kOut[k]))) ++k;
    if (k == out_len) { out = text + i; ++outs; }
  }
  if (sites != 1 || outs != 1) {
    Log("the ending: draw call %d found, way out %d - not patched\n", sites, outs);
    return;
  }
  std::memcpy(&g_ending_steam, out + 2, 4);
  g_ending_leave = uintptr_t(out + out_len);
  int32_t rel;
  std::memcpy(&rel, site + 12, 4);
  g_ending_draw = uintptr_t(site + 16) + rel;
  rel = int32_t(reinterpret_cast<uintptr_t>(&EndingStub) - uintptr_t(site + 16));
  DWORD old = 0;
  VirtualProtect(site + 12, 4, PAGE_EXECUTE_READWRITE, &old);
  std::memcpy(site + 12, &rel, 4);
  VirtualProtect(site + 12, 4, old, &old);
  FlushInstructionCache(GetCurrentProcess(), site + 12, 4);
  Log("the ending: can be left (draw call at %08x, way out %08x, Steam state %08x)\n", unsigned(uintptr_t(site)),
      unsigned(g_ending_leave), unsigned(uintptr_t(g_ending_steam)));
}

// One raw mouse event: its movement into g_mouse_dx, its buttons into g_mouse_buttons.
void TakeRawMouse(HRAWINPUT handle) {
  RAWINPUT ri;
  UINT size = sizeof(ri);
  if (GetRawInputData(handle, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) == UINT(-1) ||
      ri.header.dwType != RIM_TYPEMOUSE) return;
  const RAWMOUSE& m = ri.data.mouse;
  if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE)) InterlockedExchangeAdd(&g_mouse_dx, m.lLastX);
  const USHORT f = m.usButtonFlags;
  LONG b = g_mouse_buttons;
  if (f & RI_MOUSE_LEFT_BUTTON_DOWN) b |= 1;
  if (f & RI_MOUSE_LEFT_BUTTON_UP) b &= ~1;
  if (f & RI_MOUSE_RIGHT_BUTTON_DOWN) b |= 2;
  if (f & RI_MOUSE_RIGHT_BUTTON_UP) b &= ~2;
  if (f & RI_MOUSE_MIDDLE_BUTTON_DOWN) b |= 4;
  if (f & RI_MOUSE_MIDDLE_BUTTON_UP) b &= ~4;
  if (f & RI_MOUSE_BUTTON_4_DOWN) b |= 8;
  if (f & RI_MOUSE_BUTTON_4_UP) b &= ~8;
  if (f & RI_MOUSE_BUTTON_5_DOWN) b |= 16;
  if (f & RI_MOUSE_BUTTON_5_UP) b &= ~16;
  if (b & ~g_mouse_buttons) g_mouse_pressed_once = true;
  InterlockedExchange(&g_mouse_buttons, b);
  if (++g_raw_events == 1) Log("spinner / mouse: first mouse input\n");
}
LONG g_proc_msgs = 0;
// Route claw: every WM_INPUT waiting for the game's window, taken now (the claw update runs on the window's thread).
void DrainWindowInput() {
  if (!g_game_window) return;
  MSG queued;
  while (PeekMessageW(&queued, g_game_window, WM_INPUT, WM_INPUT, PM_REMOVE)) {
    TakeRawMouse(reinterpret_cast<HRAWINPUT>(queued.lParam));
    LagTaken(queued.time);
    DefWindowProcW(queued.hwnd, WM_INPUT, queued.wParam, queued.lParam);
    if (g_mouse_log) InterlockedIncrement(&g_lag.claw_drained);
  }
}
// Route thread (TxK PC's way): raw input on a message-only window of our own thread (RIDEV_INPUTSINK), counted only
// while one of the game's windows is in front.
LRESULT CALLBACK MouseThreadProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_INPUT) {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid == GetCurrentProcessId()) {
      TakeRawMouse(reinterpret_cast<HRAWINPUT>(lp));
      LagTaken(GetMessageTime());
    } else {
      InterlockedExchange(&g_mouse_buttons, 0);
    }
  }
  return DefWindowProcW(w, msg, wp, lp);
}
DWORD WINAPI MouseThread(void*) {
  WNDCLASSW wc{};
  wc.lpfnWndProc = MouseThreadProc;
  wc.hInstance = reinterpret_cast<HINSTANCE>(&__ImageBase);
  wc.lpszClassName = L"t4k_helper_mouse";
  RegisterClassW(&wc);
  HWND w = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
  RAWINPUTDEVICE rid{0x01, 0x02, RIDEV_INPUTSINK, w};
  const BOOL ok = w && RegisterRawInputDevices(&rid, 1, sizeof(rid));
  Log("spinner / mouse: raw mouse on our own thread %s\n", ok ? "on" : "refused");
  if (!ok) return 0;
  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
  return 0;
}
LRESULT CALLBACK GameWindowProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  InterlockedIncrement(&g_proc_msgs);
  if (g_mouse_log) {
    InterlockedIncrement(&g_lag.msgs);
    if (msg == WM_INPUT) InterlockedIncrement(&g_lag.game_inputs);
    if (msg == WM_MOUSEMOVE) InterlockedIncrement(&g_lag.moves);
  }
  KeepImport();
  if (msg == WM_INPUT && g_mouse_route != kRouteThread) {
    // The game handles one window message a frame: a mouse sending more events than that (a Steam Controller's
    // trackpad, a 1000 Hz mouse) queued them up, so the claw played movements out late, stop-start, and buttons came
    // late (owner + a player, 2026-12-12). Every WM_INPUT already waiting is taken now, with this one.
    TakeRawMouse(reinterpret_cast<HRAWINPUT>(lp));
    LagTaken(GetMessageTime());
    MSG queued;
    while (PeekMessageW(&queued, w, WM_INPUT, WM_INPUT, PM_REMOVE)) {
      TakeRawMouse(reinterpret_cast<HRAWINPUT>(queued.lParam));
      LagTaken(queued.time);
      DefWindowProcW(w, WM_INPUT, queued.wParam, queued.lParam);   // (the system's clean-up of that input)
    }
  } else if (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) {
    InterlockedExchange(&g_mouse_buttons, 0);   // (a button held while leaving the window would stay down)
  }
  const auto proc = reinterpret_cast<WNDPROC>(GetPropW(w, L"t4k_helper_proc"));
  if (msg == WM_NCDESTROY) {
    RemovePropW(w, L"t4k_helper_proc");
    SetWindowLongPtrW(w, GWLP_WNDPROC, LONG_PTR(proc));
  }
  return proc ? CallWindowProcW(proc, w, msg, wp, lp) : DefWindowProcW(w, msg, wp, lp);
}

HWND WINAPI HookCreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h,
                                HWND parent, HMENU menu, HINSTANCE inst, LPVOID param) {
  HWND wnd = g_real_create(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
  // Every top-level window it makes: the game destroys its first window and makes another (2026-12-09: the owner's
  // trackpad did nothing - only the first, soon gone, window had the mouse). Each window keeps its own procedure.
  if (wnd && !parent && !(style & WS_CHILD) && g_mouse_rate > 0) {
    g_game_window = wnd;
    SetPropW(wnd, L"t4k_helper_proc", reinterpret_cast<HANDLE>(GetWindowLongPtrW(wnd, GWLP_WNDPROC)));
    SetWindowLongPtrW(wnd, GWLP_WNDPROC, LONG_PTR(&GameWindowProc));
    if (g_mouse_route != kRouteThread) {
      RAWINPUTDEVICE rid{0x01, 0x02, 0, wnd};   // generic desktop, mouse; only while the window has the focus
      const BOOL ok = RegisterRawInputDevices(&rid, 1, sizeof(rid));
      Log("spinner / mouse: game window %p, raw mouse %s\n", static_cast<void*>(wnd), ok ? "on" : "refused");
    } else {
      Log("spinner / mouse: game window %p (raw mouse on our own thread)\n", static_cast<void*>(wnd));
    }
  }
  return wnd;
}

// The mouse's buttons in an XInput state, by their actions: fire = A, jump = right trigger, Superzapper = B,
// pause = LB, menu = X (the game's own pad layout).
void AddMouseButtons(BYTE* p, int mb) {
  WORD buttons;
  std::memcpy(&buttons, p + 4, 2);
  for (int b = 0; b < 5; ++b) {
    if (!(mb & (1 << b))) continue;
    switch (g_mouse_action[b]) {
      case kFire: buttons |= 0x1000; break;
      case kZap: buttons |= 0x2000; break;
      case kMenu: buttons |= 0x4000; break;
      case kPause: buttons |= 0x0100; break;
      case kJump: p[7] = 255; break;
      default: break;
    }
  }
  std::memcpy(p + 4, &buttons, 2);
}

// (T4K_TEST_STEAM_DETOUR=1, tests: our export diverted to the pad without the mouse's buttons, as Steam's overlay
// does with Steam Input on; with the import still on the export - T4K_TEST_OLD_IMPORT=1 - mouse buttons do nothing)
DWORD WINAPI SteamLikeGetState(DWORD user, void* state) {
  static unsigned calls = 0;
  if (++calls == 1) Log("test: the diverted export called\n");
  if (g_test_pad) {
    if (user != 0 || !g_test_has_pad) return ERROR_DEVICE_NOT_CONNECTED;
    TestPadState(state);
    return ERROR_SUCCESS;
  }
  static auto f = reinterpret_cast<DWORD(WINAPI*)(DWORD, void*)>(Real("XInputGetState"));
  return f ? f(user, state) : ERROR_DEVICE_NOT_CONNECTED;
}
void TestSteamDetour(void* exported) {
  BYTE jmp[5] = {0xE9};
  const int32_t rel = int32_t(reinterpret_cast<BYTE*>(&SteamLikeGetState) - (static_cast<BYTE*>(exported) + 5));
  std::memcpy(jmp + 1, &rel, 4);
  DWORD old;
  if (VirtualProtect(exported, 5, PAGE_EXECUTE_READWRITE, &old)) {
    std::memcpy(exported, jmp, 5);
    VirtualProtect(exported, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), exported, 5);
    Log("test: our XInputGetState export diverted (as Steam's overlay)\n");
  }
}

// (test: the screen flags after T4K_TEST_ENDING's ending began, twice a second)
void TestFlagsLog() {
  static double next = 0;
  if (Seconds() < next) return;
  next = Seconds() + 0.5;
  __try {
    DWORD flags, page;
    std::memcpy(&flags, g_test_game_seen + kGameFlags, 4);
    std::memcpy(&page, g_test_game_seen + kGameEndPage, 4);
    Log("%.2f s: screen flags %lx, ending page %lu\n", Seconds(), flags, page);
  } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// The game's XInputGetState: the system DLL's (under Steam Input: Steam's virtual pad), plus the mouse's buttons.
DWORD WINAPI GameGetState(DWORD user, void* state) {
  static auto f = reinterpret_cast<DWORD(WINAPI*)(DWORD, void*)>(Real("XInputGetState"));
  if (g_test_dump_count) TestDumps();
  if (g_test_ending < 0 && g_test_game_seen) TestFlagsLog();
  {   // (diagnostic, once 13 s in)
    static bool done = false;
    if (!done && g_game_window && Seconds() > 13) {
      done = true;
      RAWINPUTDEVICE devs[8];
      UINT n = 8;
      const UINT got = GetRegisteredRawInputDevices(devs, &n, sizeof(RAWINPUTDEVICE));
      Log("diag: proc ours %d, msgs %ld, raw events %ld, registered %d", int(GetWindowLongPtrW(g_game_window,
          GWLP_WNDPROC) == LONG_PTR(&GameWindowProc)), g_proc_msgs, g_raw_events, int(got));
      for (UINT i = 0; i < got && i < 8; ++i) Log(" [%x/%x flags %lx target %p]", devs[i].usUsagePage, devs[i].usUsage,
                                                  devs[i].dwFlags, static_cast<void*>(devs[i].hwndTarget));
      Log(", foreground %p focus-thread %lu game-thread %lu\n", static_cast<void*>(GetForegroundWindow()),
          GetWindowThreadProcessId(GetForegroundWindow(), nullptr), GetWindowThreadProcessId(g_game_window, nullptr));
    }
  }
  const auto note_start = [](DWORD u, DWORD got, const void* st) {   // (the ending: EndingLeaveC)
    if (u >= 4 || !st) return;
    WORD buttons = 0;
    if (got == ERROR_SUCCESS) std::memcpy(&buttons, static_cast<const BYTE*>(st) + 4, 2);
    if (buttons & 0x10) InterlockedOr(&g_pad_start, LONG(1u << u)); else InterlockedAnd(&g_pad_start, ~LONG(1u << u));
  };
  DWORD r;
  if (g_test_pad) {
    r = ERROR_DEVICE_NOT_CONNECTED;
    if (user == 0 && g_test_has_pad) {
      TestPadState(state);
      r = ERROR_SUCCESS;
    }
  } else {
    r = f ? f(user, state) : ERROR_DEVICE_NOT_CONNECTED;
  }
  note_start(user, r, state);
  // The mouse's buttons go to the pad the game uses (the first one connected); with no pad at all, once a mouse
  // button has been pressed, a pad of only those buttons stands in on user 0. Our own packet number moves whenever
  // what we hand over changes (the game ignores a state with an unchanged number).
  static DWORD connected = 0;
  if (user >= 4 || !state || g_mouse_rate <= 0) return r;
  {   // a pad coming or going (in the log)
    const DWORD was = connected & (1u << user);
    if (r == ERROR_SUCCESS) connected |= 1u << user; else connected &= ~(1u << user);
    if (was != (connected & (1u << user))) {
      if (r == ERROR_SUCCESS) {
        const auto* q = static_cast<const BYTE*>(state);
        short lx, ly; std::memcpy(&lx, q + 8, 2); std::memcpy(&ly, q + 10, 2);
        Log("pad: user %lu connected at %.1f s (left stick %d %d)\n", user, Seconds(), lx, ly);
      } else Log("pad: user %lu gone at %.1f s\n", user, Seconds());
    }
  }
  int mb = g_mouse_buttons;
  if (g_test_pad) mb |= TestMouseButtons();
  if (mb) g_mouse_pressed_once = true;
  const bool first = (connected & ((1u << user) - 1)) == 0;
  auto* p = static_cast<BYTE*>(state);
  if (r == ERROR_SUCCESS && first) {
    AddMouseButtons(p, mb);
  } else if (r != ERROR_SUCCESS && user == 0 && connected == 0 && g_mouse_pressed_once) {
    std::memset(p, 0, 16);
    AddMouseButtons(p, mb);
    r = ERROR_SUCCESS;
  } else {
    return r;
  }
  static DWORD last_packet = 0, last_mb = 0, packet = 0;
  DWORD real_packet;
  std::memcpy(&real_packet, p, 4);
  if (real_packet != last_packet || DWORD(mb) != last_mb || packet == 0) ++packet;
  last_packet = real_packet;
  last_mb = DWORD(mb);
  std::memcpy(p, &packet, 4);
  return r;
}

}  // namespace

extern "C" {

// XInput, forwarded to the system DLL (the ordinals of xinput1_4 / xinput1_3: the game imports ordinal 2).
DWORD WINAPI XInputGetState(DWORD user, void* state) { return GameGetState(user, state); }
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

// UNDER PROTON (the Steam Deck) Steam starts the Win10 build, whose music is xWMA only: silent there. The Win7-8 build
// beside it has the same music as WAVs. It took a launch option that swapped the folder; now the Win10 build, as it
// loads us, starts the other one and stays until it ends (Proton closes everything when the program it started ends).
// True: that was done and the game has ended. (T4K_TEST_WINE=1: as under Wine, for tests.)
bool RanOtherBuild(DWORD* code) {
  if (!GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") && !std::getenv("T4K_TEST_WINE")) return false;
  wchar_t exe[MAX_PATH] = {};
  const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (!n || n >= MAX_PATH) return false;
  wchar_t* name = wcsrchr(exe, L'\\');
  if (!name) return false;
  *name++ = 0;
  wchar_t* folder = wcsrchr(exe, L'\\');
  if (!folder || _wcsicmp(folder + 1, L"Win10") != 0) return false;
  *folder = 0;
  const std::wstring dir = std::wstring(exe) + L"\\Win7-8", other = dir + L"\\" + name;
  if (GetFileAttributesW(other.c_str()) == INVALID_FILE_ATTRIBUTES ||
      GetFileAttributesW((dir + L"\\Assets\\Sounds\\Tracks_adpcm").c_str()) == INVALID_FILE_ATTRIBUTES) return false;
  const wchar_t* rest = GetCommandLineW();   // (Steam's arguments: what follows the program's name)
  if (*rest == L'"') {
    rest = wcschr(rest + 1, L'"');
    rest = rest ? rest + 1 : L"";
  } else {
    while (*rest && *rest != L' ') ++rest;
  }
  std::wstring cmd = L"\"" + other + L"\"" + rest;
  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(other.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
    Log("under Proton: the Win7-8 build did not start (error %lu) - this one, without music\n", GetLastError());
    return false;
  }
  Log("under Proton: the Win7-8 build started (its music plays there); this one waits for it\n");
  WaitForSingleObject(pi.hProcess, INFINITE);
  GetExitCodeProcess(pi.hProcess, code);
  Log("it ended (%lx)\n", *code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return true;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_DETACH) Log("the game closed by itself (an orderly end)\n");   // (a crash or a kill: no such line)
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(inst);
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (wchar_t* slash = wcsrchr(path, L'\\')) wcscpy(slash + 1, L"t4k_autostart.log");
    std::wstring old(path);   // (the last one kept: a game that went and was started again)
    old.insert(old.size() - 4, L".old");
    MoveFileExW(path, old.c_str(), MOVEFILE_REPLACE_EXISTING);
    g_log = _wfopen(path, L"w");
    if (DWORD code = 0; RanOtherBuild(&code)) {
      if (g_log) std::fclose(g_log);
      TerminateProcess(GetCurrentProcess(), code);   // (from DllMain: nothing of the game has run)
    }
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
    g_start_ms = GetTickCount64();
    AddVectoredExceptionHandler(1, &CrashLog);
    ParseTestSwitches();
    ReadHelperSettings();
    InitializeCriticalSection(&g_lag.cs);
    ReadTestSettings();
    if (g_mouse_route == kRouteThread && g_mouse_rate > 0)
      CloseHandle(CreateThread(nullptr, 0, MouseThread, nullptr, 0, nullptr));
    HookImport();
    HookMusic();
    PatchSoundtrack();
    PatchSelectLine();
    if (std::getenv("T4K_TEST_ENDING")) TestNoSteam();
    if (std::getenv("T4K_TEST_STEAM_DETOUR")) {   // (tests: see SteamLikeGetState)
      if (std::getenv("T4K_TEST_OLD_IMPORT") && g_xi_slot) {
        DWORD old;
        VirtualProtect(g_xi_slot, sizeof(void*), PAGE_READWRITE, &old);
        *g_xi_slot = reinterpret_cast<void*>(&XInputGetState);
        VirtualProtect(g_xi_slot, sizeof(void*), old, &old);
        g_xi_slot = nullptr;
        Log("test: XInputGetState import left on the export\n");
      }
      TestSteamDetour(reinterpret_cast<void*>(&XInputGetState));
    }
    PatchWideViews();
    PatchClawStep();
    PatchEnding();
    PatchCamera();
    if (g_test_web >= 0) PatchTestWeb();
  }
  return TRUE;
}
