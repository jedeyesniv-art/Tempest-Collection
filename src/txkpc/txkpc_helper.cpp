// txkpc_helper.cpp - the collection's helper inside TxK's 2015 PC beta (the January 2015 TxK VR demo, run in 2D by
// Frogacuda's TxKLauncher: github.com/Frogacuda/TxK-VR-Demo-OpenXR-and-2D-Mod).
//
// Built 32-bit as xinput1_3.dll; the collection's launcher copies it into the patched game copy (userdata\txk_pc\Game)
// before it starts TxKLauncher, which leaves files of its own there alone. The game imports only XInputGetState from
// XInput; this DLL forwards XInput to the system DLL and adds, in monitor mode (TxK-Desktop.exe; in VR -
// TxK-Stereo-Capture.exe - the menu, pads, bindings and gameplay fixes without save states or camera changes: g_vr):
//  - the collection's settings menu (menu.cpp) on Back: drawn over the game's last picture from a hook on the swap
//    chain's Present (its vtable, found through a throwaway swap chain), with SDL's software renderer into a texture.
//    While it is open the game waits inside Present: it is paused whatever it was doing.
//  - the button bindings (controls.cpp, settings bind_*); the game's own Back (options on the title, mode change on the
//    level select, quit from pause) is on LB by default, and its prompts say so (patched in memory).
//  - the first connected pad in any XInput slot (the game reads slot 1 only).
//  - the collection's volume: master x even loudness x the menu's Volume, as FMOD's master volume (the FMOD system is
//    caught at FMOD_System_Create through the exe's import table).
// Settings: <userdata>\txkpc_settings.txt, userdata being two folders up from the game (userdata\txk_pc\Game). Halo and
// game speed there are read by the launcher at the next start (TxKLauncher --halo / --gameplay-hz).
// Log: txkpc_helper.log next to the game.
// Tests: TXKPC_TEST="<present>:<button>[:<presents held>],..." presses pad buttons (a b x y lb rb lt rt start back ls
// rs up down left right; stl / str the left stick left / right) at that Present count (counting the menu's frames too); TXKPC_SHOT="<present>:<file.bmp>,..."
// saves the picture as presented then.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi.h>
// (its function declarations renamed: this DLL defines those names itself, as exports)
#define XInputGetState XInputGetState_decl
#define XInputSetState XInputSetState_decl
#define XInputGetCapabilities XInputGetCapabilities_decl
#define XInputEnable XInputEnable_decl
#define XInputGetBatteryInformation XInputGetBatteryInformation_decl
#define XInputGetKeystroke XInputGetKeystroke_decl
#include <xinput.h>
#include <intrin.h>
#undef XInputGetState
#undef XInputSetState
#undef XInputGetCapabilities
#undef XInputEnable
#undef XInputGetBatteryInformation
#undef XInputGetKeystroke

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <unordered_map>
#include <string>
#include <vector>

#include "../controls.h"
#include "../menu.h"
#include "../settings.h"
#include "../volume.h"
#include "overlay_ps.h"
#include "overlay_vs.h"

namespace fs = std::filesystem;
extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {

// The demo's addresses (as built: base 0x400000) where the game really is. With save states on it runs the fixed-base
// copy (TxK-Desktop.fixed.exe) at 0x400000; with them off, TxK-Desktop.exe, which Windows may load anywhere (ASLR) -
// fixed addresses then read the wrong memory, and patched code holds relocated operands (2026-12-12: the mouse, the
// PS Vita camera, warp / rings steering and the bonus request did nothing there, or worse).
BYTE* GameBase() {
  static BYTE* const base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  return base;
}
uintptr_t GameAddr(uintptr_t demo) { return uintptr_t(GameBase()) + (demo - 0x400000); }
// An absolute operand as the loaded code holds it (the loader added the same difference).
uint32_t GameOperand(uint32_t demo) { return uint32_t(GameAddr(demo)); }
// The game object (G = [0x59381c]), or null.
BYTE* GameObj() {
  __try {
    return *reinterpret_cast<BYTE**>(GameAddr(0x59381c));
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return nullptr;
  }
}

const char kDefaults[] =
    "# TxK 2015 PC beta: the collection's settings (its menu: Back on the pad).\n"
    "\n"
    "# The game's sound level in the collection, 0 .. 1.5 (with the launcher's master volume and even loudness).\n"
    "volume = 1\n"
    "\n"
    "# Read by the launcher when it starts the game: the halo round the shots and the ship (t4k = the Tempest 4000\n"
    "# halo Frogacuda's launcher uses, original = the 2015 demo's own dot); the game's speed in ticks per second\n"
    "# (60 = as made; 75 = 25% faster, for 75 Hz VR headsets).\n"
    "halo = t4k\n"
    "gameplay_hz = 60\n"
    "\n"
    "# The camera: 1 = the PS Vita's (the claw stays on screen on big webs; a screen narrower than 16:9 sees as wide),\n"
    "# 0 = the 2015 demo's own (made for VR: the picture sits higher). Field of view in degrees (35 .. 80; d-pad up /\n"
    "# down changes it in play), 45 = as made, 40 = the default (owner's choice).\n"
    "camera_follow = 1\n"
    "fov = 40\n"
    "# The camera moves just enough to keep the claw this far (% of the screen) from the edges; 0 = off.\n"
    "claw_margin = 5\n"
    "# The score / lives / level texts this far (% of the screen) from the edges, at any field of view; 0 = as made.\n"
    "hud_edge = 10\n"
    "\n"
    "# In VR (PC BETA VR): steering in warps and rings - 0 = the demo's own (its slower, comfortable rings), 2 = the\n"
    "# PS Vita's, 1 = the PS Vita's with the warp's drift (warp_steer is the monitor game's).\n"
    "vr_warp_steer = 0\n"
    "\n"
    "# Your name on the high-score boards (at most 16 letters / digits / space - . ! & _); empty = the game's\n"
    "# \"last-logged\". Its rows named \"last-logged\" or the previous name (high_score_name, kept by the helper) take it.\n"
    "player_name =\n"
    "\n"
    "# Save states (1 = on; read at the game's start: 0 runs the game exactly as without them); the menu's slot, 1 .. 5\n"
    "# (files: userdata\\states\\txkpc_slotN.state).\n"
    "txkpc_states = 1\n"
    "state_slot = 1\n";

FILE* g_log = nullptr;
void Log(const char* fmt, ...) {
  if (!g_log) return;
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(g_log, fmt, ap);
  va_end(ap);
  std::fflush(g_log);
}

// The process's address space (32-bit, 2 GB unless large address aware): free in all, the largest free block.
std::string AddressSpace() {
  size_t free_total = 0, largest = 0;
  MEMORY_BASIC_INFORMATION mi{};
  for (uintptr_t a = 0x10000; a < 0xFFFF0000u; a = uintptr_t(mi.BaseAddress) + mi.RegionSize) {
    if (!VirtualQuery(reinterpret_cast<void*>(a), &mi, sizeof(mi))) break;
    if (mi.State == MEM_FREE) {
      free_total += mi.RegionSize;
      largest = std::max<size_t>(largest, mi.RegionSize);
    }
    if (uintptr_t(mi.BaseAddress) + mi.RegionSize <= a) break;
  }
  char b[96];
  std::snprintf(b, sizeof(b), "address space free %zu MB, largest block %zu MB", free_total >> 20, largest >> 20);
  return b;
}

// ---- the system XInput ----
HMODULE g_real = nullptr;
FARPROC Real(const char* name) {
  if (!g_real) {
    wchar_t sys[MAX_PATH], path[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    swprintf(path, MAX_PATH, L"%s\\xinput1_3.dll", sys);
    g_real = LoadLibraryW(path);
    if (!g_real) {   // (Windows without the DirectX 2010 runtime: the built-in one)
      swprintf(path, MAX_PATH, L"%s\\xinput1_4.dll", sys);
      g_real = LoadLibraryW(path);
    }
  }
  return g_real ? GetProcAddress(g_real, name) : nullptr;
}
using GetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
GetStateFn RealGetState() {
  static auto f = reinterpret_cast<GetStateFn>(Real("XInputGetState"));
  return f;
}

bool g_active = false;   // monitor mode (TxK-Desktop.exe): the menu etc.; else only forwarding
// VR (TxK-Stereo-Capture.exe; a player, 2026-12-06: no DualSense / DS4 in VR): only the pad - XInput pads as they
// are, else PlayStation / other pads through SDL (ReadSdlPad), pad 1 always reported connected (the game asks once).
// With g_vr (below, the default since 2026-12-13) the helper does more there; TXKPC_VR_PADS_ONLY=1: this alone.
bool g_vr_pads = false;
// VR with the helper's own work (2026-12-13; a VR player: the bonus-round fixes were "only in the flatscreen
// version", and Back - looking for our menu - quit to the title): the gameplay patches each frame from the bridge's
// TxkSubmit (VrFrame), the menu on Back drawn into both eyes, the game paused under it by its own Start. No save
// states, no camera / field-of-view changes (the headset is the camera). LB stays the bridge's recentre; the
// function bound to LB (the game's Back) moves to RB. TXKPC_VR_PADS_ONLY=1: the pads alone, as before.
bool g_vr = false;
bool g_vr_menu_open = false;   // our menu is up in the headset (the game gets an idle pad)
fs::path g_udir;
uint64_t g_presents = 0;   // Present calls (the game's and the menu's)

// ---- the mouse: its buttons' settings (the game's functions, enum Fn below), test presses ----
constexpr int kMouseButtons = 5;
const char* const kMouseKeys[kMouseButtons] = {"mouse_left", "mouse_right", "mouse_middle", "mouse_x1", "mouse_x2"};
const char* const kMouseDefaults[kMouseButtons] = {"fire", "jump", "zap", "none", "none"};
const char* const kFnNames[9] = {"none", "fire", "zap", "x", "y", "jump", "start", "options", "hold"};
LONG g_test_mdx_left = 0;            // (tests: TXKPC_TEST mdx=N, counts handed to the next claw update)
uint32_t g_test_mbuttons = 0;        // (tests: mleft / mright / mmid held now)

// ---- test input / shots ----
struct TestPress { uint64_t at, len; WORD button; bool lt, rt; SHORT lx = 0, ly = 0; int mdx = 0, mbuttons = 0; };
std::vector<TestPress> g_test;
struct TestShot { uint64_t at; std::string file; };
std::vector<TestShot> g_shots;

void ParseTests() {
  if (const char* t = std::getenv("TXKPC_TEST")) {
    std::string s = t;
    size_t p = 0;
    while (p < s.size()) {
      size_t e = s.find(',', p);
      if (e == std::string::npos) e = s.size();
      const std::string item = s.substr(p, e - p);
      p = e + 1;
      const size_t c1 = item.find(':');
      if (c1 == std::string::npos) continue;
      const size_t c2 = item.find(':', c1 + 1);
      const std::string name = item.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1);
      TestPress tp{std::strtoull(item.c_str(), nullptr, 10), c2 == std::string::npos ? 6 : std::strtoull(item.c_str() + c2 + 1, nullptr, 10), 0, false, false};
      static const struct { const char* n; WORD b; } kNames[] = {
          {"a", XINPUT_GAMEPAD_A}, {"b", XINPUT_GAMEPAD_B}, {"x", XINPUT_GAMEPAD_X}, {"y", XINPUT_GAMEPAD_Y},
          {"lb", XINPUT_GAMEPAD_LEFT_SHOULDER}, {"rb", XINPUT_GAMEPAD_RIGHT_SHOULDER}, {"start", XINPUT_GAMEPAD_START},
          {"back", XINPUT_GAMEPAD_BACK}, {"ls", XINPUT_GAMEPAD_LEFT_THUMB}, {"rs", XINPUT_GAMEPAD_RIGHT_THUMB},
          {"up", XINPUT_GAMEPAD_DPAD_UP}, {"down", XINPUT_GAMEPAD_DPAD_DOWN}, {"left", XINPUT_GAMEPAD_DPAD_LEFT},
          {"right", XINPUT_GAMEPAD_DPAD_RIGHT}};
      for (const auto& k : kNames)
        if (name == k.n) tp.button = k.b;
      tp.lt = name == "lt";
      tp.rt = name == "rt";
      if (name == "stl") tp.lx = -32767;   // the left stick held left / right
      if (name == "str") tp.lx = 32767;
      if (name == "stu") tp.ly = 32767;    // ... up / down (XInput: up is positive)
      if (name == "std") tp.ly = -32767;
      if (name.rfind("mdx=", 0) == 0) tp.mdx = std::atoi(name.c_str() + 4);   // (mouse counts, once at its start)
      if (name == "mleft") tp.mbuttons = 1;
      if (name == "mright") tp.mbuttons = 2;
      if (name == "mmid") tp.mbuttons = 4;
      g_test.push_back(tp);
      Log("test press: %llu %s (%04x) for %llu\n", (unsigned long long)tp.at, name.c_str(), tp.button,
          (unsigned long long)tp.len);
    }
  }
  if (const char* t = std::getenv("TXKPC_SHOT")) {
    std::string s = t;
    size_t p = 0;
    while (p < s.size()) {
      size_t e = s.find(',', p);
      if (e == std::string::npos) e = s.size();
      const std::string item = s.substr(p, e - p);
      p = e + 1;
      const size_t c = item.find(':');
      if (c != std::string::npos) g_shots.push_back({std::strtoull(item.c_str(), nullptr, 10), item.substr(c + 1)});
    }
  }
}

// The pad now: the first connected one (any slot), with the test presses. False: none (and no test).
// ---- other pads: PlayStation (DualSense, DualShock 4), Switch Pro and the like, through SDL's HIDAPI drivers, read as
// an Xbox pad (the game knows only XInput). Only when no XInput pad is connected. Only HIDAPI: SDL's XInput / RawInput
// (XInput pads are read above), DirectInput and Windows.Gaming.Input stay off - DirectInput and WGI would initialise
// COM on the game's thread.
SDL_Gamepad* g_sdl_pad = nullptr;
bool g_sdl_tried = false, g_sdl_ok = false;
// SDL starts at the first Present, after the save states' start-up baseline, whatever pads there are: started earlier
// (at the first XInput call) it loaded Windows DLLs before the game's own, which then came at other places - a state
// from a session without it was full of stale DLL pointers (crash in the bridge DLL, 2026-12-04). Started at one fixed
// point every session places everything alike.
bool g_sdl_start = false;
uint64_t g_sdl_update = 0, g_sdl_scan = 0;

bool ReadSdlPad(XINPUT_GAMEPAD* g) {
  if (!g_sdl_start) return false;
  if (!g_sdl_tried) {
    g_sdl_tried = true;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");   // (the game's window is not SDL's)
    SDL_SetHint(SDL_HINT_XINPUT_ENABLED, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "1");
    g_sdl_ok = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    if (g_sdl_ok) {
      SDL_SetGamepadEventsEnabled(false);   // (read directly; no event queue to empty)
      SDL_SetJoystickEventsEnabled(false);
    }
    Log("SDL gamepads (HIDAPI): %s\n", g_sdl_ok ? "on" : SDL_GetError());
  }
  if (!g_sdl_ok) return false;
  const uint64_t now = SDL_GetTicksNS();
  if (now - g_sdl_update >= 2000000ull) {   // (the game and the menu ask several times a frame)
    g_sdl_update = now;
    SDL_UpdateGamepads();
  }
  if (g_sdl_pad && !SDL_GamepadConnected(g_sdl_pad)) {
    Log("SDL pad gone\n");
    SDL_CloseGamepad(g_sdl_pad);
    g_sdl_pad = nullptr;
  }
  if (!g_sdl_pad && now - g_sdl_scan >= 500000000ull) {   // (look for one twice a second)
    g_sdl_scan = now;
    int n = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&n)) {
      if (n > 0 && (g_sdl_pad = SDL_OpenGamepad(ids[0])) != nullptr)
        Log("SDL pad: %s\n", SDL_GetGamepadName(g_sdl_pad) ? SDL_GetGamepadName(g_sdl_pad) : "?");
      SDL_free(ids);
    }
  }
  if (!g_sdl_pad) return false;
  auto b = [](SDL_GamepadButton x) { return SDL_GetGamepadButton(g_sdl_pad, x); };
  WORD w = 0;
  if (b(SDL_GAMEPAD_BUTTON_SOUTH)) w |= XINPUT_GAMEPAD_A;   // (by position: Cross on PlayStation = A)
  if (b(SDL_GAMEPAD_BUTTON_EAST)) w |= XINPUT_GAMEPAD_B;
  if (b(SDL_GAMEPAD_BUTTON_WEST)) w |= XINPUT_GAMEPAD_X;
  if (b(SDL_GAMEPAD_BUTTON_NORTH)) w |= XINPUT_GAMEPAD_Y;
  if (b(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)) w |= XINPUT_GAMEPAD_LEFT_SHOULDER;
  if (b(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) w |= XINPUT_GAMEPAD_RIGHT_SHOULDER;
  if (b(SDL_GAMEPAD_BUTTON_START)) w |= XINPUT_GAMEPAD_START;
  if (b(SDL_GAMEPAD_BUTTON_BACK) || b(SDL_GAMEPAD_BUTTON_TOUCHPAD)) w |= XINPUT_GAMEPAD_BACK;   // Create / touchpad
  if (b(SDL_GAMEPAD_BUTTON_LEFT_STICK)) w |= XINPUT_GAMEPAD_LEFT_THUMB;
  if (b(SDL_GAMEPAD_BUTTON_RIGHT_STICK)) w |= XINPUT_GAMEPAD_RIGHT_THUMB;
  if (b(SDL_GAMEPAD_BUTTON_DPAD_UP)) w |= XINPUT_GAMEPAD_DPAD_UP;
  if (b(SDL_GAMEPAD_BUTTON_DPAD_DOWN)) w |= XINPUT_GAMEPAD_DPAD_DOWN;
  if (b(SDL_GAMEPAD_BUTTON_DPAD_LEFT)) w |= XINPUT_GAMEPAD_DPAD_LEFT;
  if (b(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) w |= XINPUT_GAMEPAD_DPAD_RIGHT;
  g->wButtons = w;
  static WORD logged = 0;
  static int changes = 0;
  if (w != logged && changes < 40) {   // (the first presses in the log: does the pad reach the game?)
    logged = w;
    ++changes;
    Log("SDL pad buttons %04x (present %llu)\n", w, (unsigned long long)g_presents);
  }
  auto axis = [](SDL_GamepadAxis a) { return int(SDL_GetGamepadAxis(g_sdl_pad, a)); };
  auto trig = [&](SDL_GamepadAxis a) { return BYTE(std::clamp(axis(a), 0, 32767) * 255 / 32767); };
  auto up = [&](SDL_GamepadAxis a) { return SHORT(std::clamp(-axis(a), -32768, 32767)); };   // (SDL: down is +)
  g->bLeftTrigger = trig(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
  g->bRightTrigger = trig(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
  g->sThumbLX = SHORT(axis(SDL_GAMEPAD_AXIS_LEFTX));
  g->sThumbLY = up(SDL_GAMEPAD_AXIS_LEFTY);
  g->sThumbRX = SHORT(axis(SDL_GAMEPAD_AXIS_RIGHTX));
  g->sThumbRY = up(SDL_GAMEPAD_AXIS_RIGHTY);
  return true;
}

bool ReadPad(XINPUT_STATE* st) {
  std::memset(st, 0, sizeof(*st));
  bool ok = false;
  if (GetStateFn f = RealGetState())
    for (DWORD i = 0; i < 4 && !ok; ++i)
      if ((ok = f(i, st) == ERROR_SUCCESS)) {
        // the first 60 changes in the log, like SDL's pads (Steam's virtual pad: what Steam Input sends)
        static WORD last = 0;
        static BYTE last_lt = 0, last_rt = 0;
        static int logged = 0;
        const BYTE lt = st->Gamepad.bLeftTrigger > 47, rt = st->Gamepad.bRightTrigger > 47;
        if ((st->Gamepad.wButtons != last || lt != last_lt || rt != last_rt) && logged < 60) {
          ++logged;
          Log("XInput pad %lu buttons %04x lt %d rt %d (present %llu)\n", i, st->Gamepad.wButtons, lt, rt,
              (unsigned long long)g_presents);
        }
        last = st->Gamepad.wButtons;
        last_lt = lt;
        last_rt = rt;
      }
  if (!ok && !std::getenv("TXKPC_NO_SDL_PADS")) {
    std::memset(st, 0, sizeof(*st));
    if ((ok = ReadSdlPad(&st->Gamepad))) st->dwPacketNumber = DWORD(SDL_GetTicksNS() / 1000000);
  }
  // (TXKPC_TEST_LATE=1: the test presses only from where SDL's pads start - a pad that comes late, like a DualSense)
  static const bool late = std::getenv("TXKPC_TEST_LATE") != nullptr;
  if (!g_test.empty() && !(late && !g_sdl_start)) {
    if (!ok) std::memset(st, 0, sizeof(*st));
    ok = true;
    // (the mouse's: counts once, at the press's first present; buttons while it lasts)
    static uint64_t mdx_done = 0;
    g_test_mbuttons = 0;
    for (const TestPress& t : g_test) {
      if (!t.mdx || g_presents < t.at || t.at < mdx_done) continue;
      g_test_mdx_left += t.mdx;
      mdx_done = t.at + 1;
    }
    for (const TestPress& t : g_test)
      if (g_presents >= t.at && g_presents < t.at + t.len) {
        g_test_mbuttons |= uint32_t(t.mbuttons);
        st->Gamepad.wButtons |= t.button;
        if (t.lt) st->Gamepad.bLeftTrigger = 255;
        if (t.rt) st->Gamepad.bRightTrigger = 255;
        if (t.lx) st->Gamepad.sThumbLX = t.lx;
        if (t.ly) st->Gamepad.sThumbLY = t.ly;
      }
  }
  return ok;
}

// ---- controls: the game's buttons as functions ----
enum Fn { kNone, kFire, kZap, kX, kY, kJump, kStart, kOptions, kHold, kFnCount };

// Held bits in controls:: order (a b x y lb rb lt rt start ls rs).
// Keyboard (controls:: keys, bound in the menu): no SDL window in here, so key states come from Windows - only while
// one of the game's windows has the focus. SDL scancodes (by key position) to Windows virtual keys.
int ScancodeToVk(SDL_Scancode k) {
  if (k >= SDL_SCANCODE_A && k <= SDL_SCANCODE_Z) return 'A' + (k - SDL_SCANCODE_A);
  if (k >= SDL_SCANCODE_1 && k <= SDL_SCANCODE_9) return '1' + (k - SDL_SCANCODE_1);
  if (k >= SDL_SCANCODE_F1 && k <= SDL_SCANCODE_F12) return VK_F1 + (k - SDL_SCANCODE_F1);
  if (k >= SDL_SCANCODE_KP_1 && k <= SDL_SCANCODE_KP_9) return VK_NUMPAD1 + (k - SDL_SCANCODE_KP_1);
  switch (k) {
    case SDL_SCANCODE_0: return '0';
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return VK_RETURN;
    case SDL_SCANCODE_BACKSPACE: return VK_BACK;
    case SDL_SCANCODE_TAB: return VK_TAB;
    case SDL_SCANCODE_SPACE: return VK_SPACE;
    case SDL_SCANCODE_MINUS: return VK_OEM_MINUS;
    case SDL_SCANCODE_EQUALS: return VK_OEM_PLUS;
    case SDL_SCANCODE_LEFTBRACKET: return VK_OEM_4;
    case SDL_SCANCODE_RIGHTBRACKET: return VK_OEM_6;
    case SDL_SCANCODE_BACKSLASH: return VK_OEM_5;
    case SDL_SCANCODE_SEMICOLON: return VK_OEM_1;
    case SDL_SCANCODE_APOSTROPHE: return VK_OEM_7;
    case SDL_SCANCODE_GRAVE: return VK_OEM_3;
    case SDL_SCANCODE_COMMA: return VK_OEM_COMMA;
    case SDL_SCANCODE_PERIOD: return VK_OEM_PERIOD;
    case SDL_SCANCODE_SLASH: return VK_OEM_2;
    case SDL_SCANCODE_CAPSLOCK: return VK_CAPITAL;
    case SDL_SCANCODE_INSERT: return VK_INSERT;
    case SDL_SCANCODE_HOME: return VK_HOME;
    case SDL_SCANCODE_PAGEUP: return VK_PRIOR;
    case SDL_SCANCODE_DELETE: return VK_DELETE;
    case SDL_SCANCODE_END: return VK_END;
    case SDL_SCANCODE_PAGEDOWN: return VK_NEXT;
    case SDL_SCANCODE_RIGHT: return VK_RIGHT;
    case SDL_SCANCODE_LEFT: return VK_LEFT;
    case SDL_SCANCODE_DOWN: return VK_DOWN;
    case SDL_SCANCODE_UP: return VK_UP;
    case SDL_SCANCODE_KP_DIVIDE: return VK_DIVIDE;
    case SDL_SCANCODE_KP_MULTIPLY: return VK_MULTIPLY;
    case SDL_SCANCODE_KP_MINUS: return VK_SUBTRACT;
    case SDL_SCANCODE_KP_PLUS: return VK_ADD;
    case SDL_SCANCODE_KP_0: return VK_NUMPAD0;
    case SDL_SCANCODE_KP_PERIOD: return VK_DECIMAL;
    case SDL_SCANCODE_LCTRL: return VK_LCONTROL;
    case SDL_SCANCODE_LSHIFT: return VK_LSHIFT;
    case SDL_SCANCODE_LALT: return VK_LMENU;
    case SDL_SCANCODE_RCTRL: return VK_RCONTROL;
    case SDL_SCANCODE_RSHIFT: return VK_RSHIFT;
    case SDL_SCANCODE_RALT: return VK_RMENU;
    default: return 0;
  }
}
bool GameHasFocus() {
  DWORD pid = 0;
  const HWND w = GetForegroundWindow();
  return w && GetWindowThreadProcessId(w, &pid) && pid == GetCurrentProcessId();
}
bool InGameFocus() { return GameHasFocus(); }
bool WindowsKeyReader(SDL_Scancode k) {
  const int vk = ScancodeToVk(k);
  return vk && GameHasFocus() && (GetAsyncKeyState(vk) & 0x8000);
}

uint32_t HeldBits(const XINPUT_GAMEPAD& g) {
  const WORD w = g.wButtons;
  const bool on[controls::kButtonCount] = {
      (w & XINPUT_GAMEPAD_A) != 0, (w & XINPUT_GAMEPAD_B) != 0, (w & XINPUT_GAMEPAD_X) != 0,
      (w & XINPUT_GAMEPAD_Y) != 0, (w & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0, (w & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0,
      g.bLeftTrigger > 47, g.bRightTrigger > 47, (w & XINPUT_GAMEPAD_START) != 0,
      (w & XINPUT_GAMEPAD_LEFT_THUMB) != 0, (w & XINPUT_GAMEPAD_RIGHT_THUMB) != 0};
  uint32_t m = 0;
  for (int b = 0; b < controls::kButtonCount; ++b)
    if (on[b]) m |= 1u << b;
  return m;
}

namespace arena { extern bool g_on; }   // (arena.h, below)

fs::path SlotPath() {
  const int slot = std::clamp(int(settings::Num("state_slot", 1)), 1, 5);
  return g_udir / "states" / ("txkpc_slot" + std::to_string(slot) + ".state");
}

// "Empty", or when the slot's state was saved ("4 Dec 21:07").
std::string SlotInfo() {
  WIN32_FILE_ATTRIBUTE_DATA a;
  if (!GetFileAttributesExW(SlotPath().c_str(), GetFileExInfoStandard, &a)) return "Empty";
  FILETIME local;
  SYSTEMTIME t;
  if (!FileTimeToLocalFileTime(&a.ftLastWriteTime, &local) || !FileTimeToSystemTime(&local, &t)) return "Saved";
  static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  char b[32];
  std::snprintf(b, sizeof(b), "%d %s %02d:%02d", t.wDay, kMonths[(t.wMonth + 11) % 12], t.wHour, t.wMinute);
  return b;
}

constexpr int kPlayerNameAction = menu::kGameAction;
constexpr int kBonusRingsAction = menu::kGameAction + 1, kBonusPathAction = menu::kGameAction + 2;
int g_bonus_request = -1;   // (test menu: a bonus round of this kind - 0 rings, 1 green path - at the next Present)

void InstallMenu() {
  // Xbox buttons as the game has them; Back opens this menu, so the game's Back (options on the title, mode change on
  // the level select, quit from pause) moves to LB. The hold (the Vita's L) is the game's left trigger: its button map
  // (0x406230) makes LB a second Start (0x100 -> 0x2000, as Start 0x10), and LT past half is its bit 0x10 (0x40647a;
  // RT 0x20 = jump). Owner, 2026-12-04: sending LB for the hold made LT act as Start.
  //                                             a      b     x   y   lb        rb     lt     rt     start   ls     rs
  const int defaults[controls::kButtonCount] = {kFire, kZap, kX, kY, kOptions, kNone, kHold, kJump, kStart, kNone, kNone};
  controls::Setup({{"fire", "Fire / select (A)"}, {"zap", "Superzapper / back (B)"}, {"x", "X"},
                   {"y", "Y (quit on the title)"}, {"jump", "Jump (RT)"}, {"start", "Start / pause"},
                   {"options", "Options / mode (Back)"}, {"hold", "Hold (the game's LT)"}},
                  defaults);
  // Keys as the PS Vita TxK's (txk_menu.cpp): Z fire, X Superzapper, A / S the other two, W jump (R), Q hold (L),
  // Enter start, Tab options (Select).
  controls::SetupKeys({"Z", "X", "A", "S", "W", "Return", "Tab", "Q"});
  controls::SetKeyReader(&WindowsKeyReader);
  controls::KeyDown(SDL_SCANCODE_UNKNOWN);   // (reads the test switch CONTROLS_TEST_KEYS now, before the game's runtime)
  menu::SetAccent(80 / 255.f, 200 / 255.f, 1.f);   // TxK's launcher colour
  menu::Page p;
  p.Button("Resume", menu::kClose, true);
  p.Header("GAME");
  if (g_vr) {   // (in VR the headset is the camera; the rings keep the demo's comfortable pace unless chosen)
    p.Choice("Steering in warps and rings (VR)", "vr_warp_steer", {"0", "2", "1"},
             {"Original (VR demo)", "PS Vita without the drift", "PS Vita (inverted, warp with inertia + drift)"});
  } else {
    p.Choice("Camera", "camera_follow", {"1", "0"}, {"PS Vita", "Original (VR demo)"});
    p.Choice("Field of view (d-pad up / down in play)", "fov", {"35", "40", "45", "50", "55", "60", "65", "70", "75", "80"},
             {"35", "40", "45 (as made)", "50", "55", "60", "65", "70", "75", "80"})->def_value = "40";
    p.Choice("Keep the claw in view", "claw_margin", {"5", "10", "0"}, {"5% from the edge", "10% from the edge", "Off"})
        ->def_value = "5";
    p.Choice("Steering in warps and rings", "warp_steer", {"1", "2", "0"},
             {"PS Vita (inverted, warp with inertia + drift)", "PS Vita without the drift", "Original (VR demo)"});
    p.Choice("Green path camera", "tube_camera", {"1", "2", "0"},
             {"Near the centre (ship in view)", "On the tube's axis", "Original (on the wall)"});
    p.Choice("Score and lives", "hud_edge", {"15", "10", "5", "0"},
             {"15% from the edge", "10% from the edge", "5% from the edge", "As made"})
        ->def_value = "10";
  }
  p.Choice("Level-end web", "web_fill_gate", {"1", "0"},
           {"Shatters away (PS Vita)", "Fill comes back (2015 beta)"});
  p.Choice("Enemy deaths", "ox_death_pop", {"1", "0"},
           {"Gone after the burst (PS Vita)", "Linger (2015 beta)"});
  p.Text("Player name (high scores)", "player_name", "", 16, kPlayerNameAction);
  p.Choice("Halo (next start)", "halo", {"t4k", "original"}, {"Tempest 4000 (Frogacuda's)", "Original 2015 dot"});
  p.Choice("Game speed (next start)", "gameplay_hz", {"60", "75"}, {"Normal (60 ticks)", "Faster (75 ticks, VR)"});
  if (!g_vr) {   // (VR: none - its bridge keeps state of its own outside the game's memory)
    p.Header("SAVE STATES");
    if (arena::g_on) {
      p.Choice("Save slot", "state_slot", {"1", "2", "3", "4", "5"}, {"1", "2", "3", "4", "5"});
      p.Button("  Save state", menu::kSaveState)->slot_info = true;
      p.Button("  Load state", menu::kLoadState)->slot_info = true;
    }
    p.Choice("Save states (next start)", "txkpc_states", {"1", "0"}, {"On", "Off"});
  }
  p.Header("SPINNER / MOUSE");   // (a USB spinner / trackball / mouse turns the claw, with the pad)
  p.Number("Spinner / mouse (0 = off)", "mouse", 0, 5, 0.05, "%.2fx", 1);
  auto mouse_on = [] { return settings::Num("mouse", 1) > 0; };
  p.Choice("  Spinner direction", "mouse_reverse", {"0", "1"}, {"Normal", "Reversed"})->when = mouse_on;
  p.Choice("  Top speed", "mouse_speed", {"15", "30", "45", "60", "90", "0"},
           {"15 lanes/s", "30 lanes/s", "45 lanes/s", "60 lanes/s", "90 lanes/s", "Unlocked"})->def_value = "0";
  p.items.back().when = mouse_on;
  static const char* const kMouseLabels[kMouseButtons] = {"  Mouse 1 (left)", "  Mouse 2 (right)",
                                                          "  Mouse 3 (middle)", "  Mouse 4 (side, back)",
                                                          "  Mouse 5 (side, forward)"};
  for (int i = 0; i < kMouseButtons; ++i) {
    p.Choice(kMouseLabels[i], kMouseKeys[i], {"fire", "zap", "jump", "hold", "x", "y", "start", "options", "none"},
             {"Fire", "Superzapper", "Jump", "Hold", "X", "Y", "Start / pause", "Options / mode", "Nothing"})
        ->def_value = kMouseDefaults[i];
    p.items.back().when = mouse_on;
  }
  p.Header("CONTROLS");
  p.Binds();
  p.Header("AUDIO");
  p.Choice("Volume", "volume", {"0", "0.25", "0.5", "0.75", "1", "1.25", "1.5"},
           {"Off", "25%", "50%", "75%", "100%", "125%", "150%"})->def_value = "1";
  // the launcher's jukebox plays on over the game, the game's own music off (launcher.cpp JukeboxInGame)
  p.Choice("Jukebox plays during gameplay", "jukebox_in_game", {"0", "1"}, {"Off", "On"});
  p.Header("CHEATS");
  // (PatchLevelSelect: levels you haven't reached begin with 3 lives; your save keeps only the levels really reached)
  p.Choice("Unlock all levels (level select)", "txkpc_unlock_levels", {"0", "1"}, {"Off", "On: all 100"});
  p.Header("TEST (DURING PLAY)");
  p.Button("Start a bonus round: rings", kBonusRingsAction);
  p.Button("Start a bonus round: green path", kBonusPathAction);
  p.Header("");
  p.ResetAll();
  p.Button("Return to launcher", menu::kQuit, true);
  menu::SetPage(g_vr ? "TxK 2015 PC BETA VR - SETTINGS" : "TxK 2015 PC BETA - SETTINGS", std::move(p));
  menu::SetSlotInfo(SlotInfo);
}

// ---- the game's XInput: bindings applied, Back held back for the menu ----
bool g_menu_request = false;   // Back pressed: the menu opens at the next Present
WORD g_prev_buttons = 0;       // the pad's buttons at the last Present (Back is looked for there: every frame, also
                               // when the game doesn't read the pad - on some title transitions it doesn't)
uint32_t g_latch = 0;          // buttons held when the menu closed: kept from the game until released
DWORD g_packet = 0;
XINPUT_GAMEPAD g_last_out{};
WORD g_inject = 0;              // (VR) buttons handed to the game until frame g_inject_until: its Start to pause / resume
uint64_t g_inject_until = 0;

// The field of view on the d-pad (owner, 2026-12-04): in play, up widens it and down narrows it, 5 degrees a press,
// 35 .. 80 (the menu's choices); up / down are kept from the game then (it doesn't use them in play). Elsewhere -
// the title, the game's menus and its pause - they reach the game as before. The movement keys count as the d-pad.
constexpr double kFovMin = 35, kFovMax = 80, kFovStep = 5;
bool InPlayNow();
void FovOnDpad(XINPUT_GAMEPAD& g) {
  static WORD prev = 0;
  const WORD ud = g.wButtons & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN);
  if (!InPlayNow()) { prev = ud; return; }
  const WORD pressed = ud & ~prev;
  prev = ud;
  g.wButtons &= ~(XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN);
  const int dir = (pressed & XINPUT_GAMEPAD_DPAD_UP) ? 1 : (pressed & XINPUT_GAMEPAD_DPAD_DOWN) ? -1 : 0;
  if (!dir) return;
  const double was = std::clamp(settings::Num("fov", 40), kFovMin, kFovMax);
  const double now = std::clamp(std::round(was / kFovStep) * kFovStep + dir * kFovStep, kFovMin, kFovMax);
  if (now != was) settings::Save("fov", std::to_string(int(now)));
  menu::Toast("Field of view " + std::to_string(int(now)) + (now == 45 ? " (as made)" : ""), SDL_GetTicksNS());
}

// ---- warp steering (2026-12-07; owner: "the Vita version has inverted controls in this section with a lot of inertia
// to make hitting the centre a challenge"). The demo's warp between levels (claw state 5 = [[0x59381c]+0x680]+0xfc;
// update 0x418d30) moves the claw's warp position (claw +0x210 x, +0x218 y, doubles, clamped +-2.5 / +-1.5) by
// 0.05 x the game's stick (+0x108 / +0x10c = stick x 0.5, up positive) each game frame: straight, no inertia. The
// PS Vita's update (eboot 0x81022aea) is the same formula with the same constants, so its feel comes from its input
// (Vita stick y grows downward; its smoothing not traced). Here, "Warp steering: PS Vita" (warp_steer = 1): in the
// warp the stick pushes (acceleration, y inverted), friction slows, the position is ours and the game gets a centred
// stick. A position changed by anything else (a state load, the game's own d-pad term) is taken as it is.
// DRIFT (owner, 2026-12-07, after trying it: "in TxK Vita the control kind of fights the player a little, it drifts
// and you need to constantly work to stay centred"): warp_steer = 1 adds a slowly wandering push (two sines per axis,
// fresh phases each warp; kDrift units/s^2) and a push away from the centre (kPush x position): the middle is a
// balance point you hold, not a resting place. warp_steer = 2 = PS Vita without the drift. (The Vita's warp code has
// no drift term of its own - its feel likely comes from the hardware / the Vita's other inputs; this is a stand-in.)
bool g_warp_vita = true;
bool g_warp_drift = true;
void WarpSteer(XINPUT_GAMEPAD& g) {
  static bool active = false;
  static double vx = 0, vy = 0, px = 0, py = 0;
  static LARGE_INTEGER last{};
  static const double kAccel = std::getenv("TXKPC_WARP_ACCEL") ? std::atof(std::getenv("TXKPC_WARP_ACCEL")) : 1.6;
  static const double kFriction = std::getenv("TXKPC_WARP_FRICTION") ? std::atof(std::getenv("TXKPC_WARP_FRICTION")) : 1.4;
  static const double kDrift = std::getenv("TXKPC_WARP_DRIFT") ? std::atof(std::getenv("TXKPC_WARP_DRIFT")) : 0.8;
  static const double kPush = std::getenv("TXKPC_WARP_PUSH") ? std::atof(std::getenv("TXKPC_WARP_PUSH")) : 0.4;
  static double t = 0, ph[4] = {0, 0, 0, 0};
  LARGE_INTEGER now, freq;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&freq);
  const double dt = active ? std::min(double(now.QuadPart - last.QuadPart) / double(freq.QuadPart), 0.05) : 0.0;
  last = now;
  if (!g_warp_vita) { active = false; return; }
  BYTE* gm = GameObj();
  __try {
    BYTE* c = gm ? *reinterpret_cast<BYTE**>(gm + 0x680) : nullptr;
    const bool warp = c && *reinterpret_cast<int*>(c + 0xfc) == 5 && *reinterpret_cast<BYTE**>(c + 0x1c) == gm &&
                      (gm[0x64] & 3) == 0 && !*reinterpret_cast<void**>(gm + 0x70c8);
    if (!warp) { active = false; return; }
    double& cx = *reinterpret_cast<double*>(c + 0x210);
    double& cy = *reinterpret_cast<double*>(c + 0x218);
    if (!active || std::abs(cx - px) > 1e-6 || std::abs(cy - py) > 1e-6) {   // (new warp, or moved by the game)
      vx = vy = 0;
      px = cx;
      py = cy;
      active = true;
      t = 0;
      uint64_t r = uint64_t(now.QuadPart) * 6364136223846793005ull + 1442695040888963407ull;
      for (double& p : ph) {
        r = r * 6364136223846793005ull + 1442695040888963407ull;
        p = double(r >> 11) / double(1ull << 53) * 6.283185307179586;
      }
    }
    auto axis = [](SHORT v) {   // -1 .. 1 past a dead zone
      const double a = std::max(-1.0, double(v) / 32767.0), dz = 0.24;
      return std::abs(a) < dz ? 0.0 : (a - std::copysign(dz, a)) / (1 - dz);
    };
    const double sx = axis(g.sThumbLX), sy = -axis(g.sThumbLY);   // (y inverted, as the Vita)
    double dx = 0, dy = 0;   // the drift's push
    if (g_warp_drift) {
      t += dt;
      dx = kDrift * (0.65 * std::sin(0.83 * t + ph[0]) + 0.35 * std::sin(2.17 * t + ph[1])) + kPush * px;
      dy = kDrift * (0.65 * std::sin(0.71 * t + ph[2]) + 0.35 * std::sin(1.93 * t + ph[3])) + kPush * py;
    }
    vx += (kAccel * sx + dx - kFriction * vx) * dt;
    vy += (kAccel * sy + dy - kFriction * vy) * dt;
    px += vx * dt;
    py += vy * dt;
    if (px > 2.5 || px < -2.5) { px = std::clamp(px, -2.5, 2.5); vx = 0; }
    if (py > 1.5 || py < -1.5) { py = std::clamp(py, -1.5, 1.5); vy = 0; }
    cx = px;
    cy = py;
    g.sThumbLX = g.sThumbLY = 0;   // (the game adds nothing itself)
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    active = false;
  }
}

// ---- spinner / mouse (2026-12-12; owner: "add mouse support to TxK ... the unlocked option like 4k, customisable
// buttons for the mouse, mix mouse and pad"). USB spinners are mice. As Tempest 4000's helper: relative mouse X turns
// the claw, 64 counts a lane at 1x (mouse = 0 .. 5, 0 = off; mouse_reverse = 1 the other way), at up to mouse_speed
// lanes a second (45 = 0.75 lanes a 60 Hz tick; 0 = unlocked, the default (owner): all at once, no 3-lane cap); each mouse button does one
// of the game's functions (mouse_left / _right / _middle / _x1 / _x2 = fire zap x y jump start options hold none),
// ORed with the pad's and the keys' - mouse and pad together.
// The claw (claw = [G+0x680], G = [0x59381c]): position in lanes = double claw+0x20, velocity claw+0x38; the update
// 0x419f12 (states other than 4 / 5) adds velocity to position at 0x41a21f ("fld [ebx+20h] / fadd [ebx+38h] / fstp
// [ebx+20h]", 9 bytes, one place) -> a call to ClawStub: the same, then ClawMouseC moves the position by the mouse's
// lanes (wrapped on a closed web, stopped at an open web's ends) before the game's own wrap / stop / lane-change sound.
// The stick's input there = stick x (G+0x108) x G+0x1858 (the web's direction factor): the mouse takes that factor's
// sign, so mouse right = stick right. Points round the web = [[G+0x944]] (a closed web wraps at that); closed =
// [G+0x944]+0xc0 & G+0x182b; an open web's ends: 0 and [G+0x1854] - 1 (the game's own limits at 0x419f4e).
// Mouse input: raw input on our own message-only window (RIDEV_INPUTSINK, a thread of ours), counted only
// while one of the game's windows has the focus.
volatile LONG g_mouse_dx = 0;        // counts since the last claw update
volatile LONG g_mouse_buttons = 0;   // 1 left, 2 right, 4 middle, 8 / 16 side
volatile LONG g_raw_events = 0;
double g_travel = 0;                 // lanes still to move

bool InGameFocus();
LRESULT CALLBACK MouseWindowProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_INPUT) {
    RAWINPUT ri;
    UINT size = sizeof(ri);
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
        ri.header.dwType == RIM_TYPEMOUSE) {
      if (!InGameFocus()) {
        InterlockedExchange(&g_mouse_buttons, 0);
      } else {
        const RAWMOUSE& m = ri.data.mouse;
        if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE)) InterlockedExchangeAdd(&g_mouse_dx, m.lLastX);
        const USHORT f = m.usButtonFlags;
        LONG b = g_mouse_buttons;
        static const USHORT kDown[kMouseButtons] = {RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_RIGHT_BUTTON_DOWN,
                                                    RI_MOUSE_MIDDLE_BUTTON_DOWN, RI_MOUSE_BUTTON_4_DOWN,
                                                    RI_MOUSE_BUTTON_5_DOWN};
        for (int i = 0; i < kMouseButtons; ++i) {
          if (f & kDown[i]) b |= 1 << i;
          if (f & (kDown[i] << 1)) b &= ~(1 << i);   // (each _UP flag is its _DOWN flag x 2)
        }
        InterlockedExchange(&g_mouse_buttons, b);
        if (InterlockedIncrement(&g_raw_events) == 1) Log("spinner / mouse: first mouse input\n");
      }
    }
  }
  return DefWindowProcW(w, msg, wp, lp);
}
DWORD WINAPI MouseThread(void*) {
  WNDCLASSW wc{};
  wc.lpfnWndProc = MouseWindowProc;
  wc.hInstance = reinterpret_cast<HINSTANCE>(&__ImageBase);
  wc.lpszClassName = L"txkpc_helper_mouse";
  RegisterClassW(&wc);
  HWND w = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
  RAWINPUTDEVICE rid{0x01, 0x02, RIDEV_INPUTSINK, w};   // generic desktop, mouse; also while not in front (we check)
  const BOOL ok = w && RegisterRawInputDevices(&rid, 1, sizeof(rid));
  Log("spinner / mouse: raw mouse %s\n", ok ? "on" : "refused");
  if (!ok) return 0;
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
  return 0;
}
void StartMouse() { CloseHandle(CreateThread(nullptr, 0, MouseThread, nullptr, 0, nullptr)); }

// The functions the mouse's buttons hold now (bits 1 << Fn).
uint32_t MouseFns() {
  if (settings::Num("mouse", 1) <= 0) return 0;
  const uint32_t b = uint32_t(g_mouse_buttons) | g_test_mbuttons;
  uint32_t fns = 0;
  for (int i = 0; i < kMouseButtons; ++i) {
    if (!(b & (1u << i))) continue;
    const std::string what = settings::Str(kMouseKeys[i], kMouseDefaults[i]);
    for (int f = 1; f < kFnCount; ++f)
      if (what == kFnNames[f]) fns |= 1u << f;
  }
  return fns;
}

double Seconds() {
  static LARGE_INTEGER f{}, t0{};
  if (!f.QuadPart) { QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0); }
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return double(t.QuadPart - t0.QuadPart) / double(f.QuadPart);
}

void ClawMove(BYTE* claw, LONG dx, double dt, double now, double rate, double top, bool reverse);
// After the game's position += velocity: the mouse's lanes. Game thread, from ClawStub (x87 untouched: SSE2 only).
extern "C" void __cdecl ClawMouseC(BYTE* claw) {
  static double last = -1;
  const double now = Seconds();
  const double dt = last < 0 ? 0 : now - last;
  last = now;
  LONG dx = InterlockedExchange(&g_mouse_dx, 0);
  if (g_test_mdx_left) { dx += g_test_mdx_left; g_test_mdx_left = 0; }
  if (dt > 0.15) { dx = 0; g_travel = 0; }   // (the first update after menus / pause / death / the warp)
  const double rate = std::clamp(settings::Num("mouse", 1), 0.0, 5.0);
  if (rate <= 0) { g_travel = 0; return; }
  const double top = settings::Num("mouse_speed", 0);   // lanes a second; 0 = unlocked (default)
  const bool reverse = settings::Num("mouse_reverse", 0) != 0;
  ClawMove(claw, dx, dt, now, rate, top, reverse);
}
void ClawMove(BYTE* claw, LONG dx, double dt, double now, double rate, double top, bool reverse) {
  static const bool log = std::getenv("TXKPC_MOUSELOG") != nullptr || std::getenv("TXKPC_TEST") != nullptr;
  __try {
    BYTE* g = *reinterpret_cast<BYTE**>(claw + 0x1c);
    BYTE* rec = *reinterpret_cast<BYTE**>(g + 0x944);
    const float factor = *reinterpret_cast<float*>(g + 0x1858);
    const int lanes = *reinterpret_cast<int*>(rec);
    const bool closed = (g[0x182b] & rec[0xc0]) != 0;
    double& pos = *reinterpret_cast<double*>(claw + 0x20);
    g_travel += double(dx) / 64.0 * rate * (factor < 0 ? -1.0 : 1.0) * (reverse ? -1.0 : 1.0);
    double add;
    if (top > 0) {
      g_travel = std::clamp(g_travel, -3.0, 3.0);
      const double most = top * std::clamp(dt, 1.0 / 240, 1.0 / 20);
      add = std::clamp(g_travel, -most, most);
    } else {
      add = g_travel;
    }
    const double was = pos;
    // The claw's facing (float -1 / 1, claw+0x49c): the update sets it to the sign of the stick's input (the way the
    // position moves) while the stick is pushed and eases claw+0x498 (0 .. 1) towards that side, which picks the claw's
    // end the shots leave from. The mouse never touched the stick, so every shot left from one side (a Deck spinner
    // player, 2026-12-13; T4K the same, xinput_proxy.cpp kClawFacing). Set from the mouse's own movement.
    if (add != 0 && lanes > 1) *reinterpret_cast<float*>(claw + 0x49c) = add > 0 ? 1.f : -1.f;
    if (add != 0 && lanes > 1) {
      if (closed) {   // round the web: 0 .. lanes
        g_travel -= add;
        double p = pos + add;
        while (p < 0) p += lanes;
        while (p >= lanes) p -= lanes;
        pos = p;
      } else {        // stopped at the game's own ends (0 .. [G+0x1854] - 1: 13.99 on a 16-point web), the rest dropped
        const double top = double(*reinterpret_cast<float*>(g + 0x1854)) - 1.0;
        const double p = std::clamp(pos + add, 0.0, std::max(0.0, top));
        if (p != pos + add) g_travel = 0; else g_travel -= add;
        pos = p;
      }
    }
    if (log) {
      static double next = 0;
      if (dx || add != 0 || now >= next) {
        next = now + 0.5;
        Log("%.2f s: claw %.4f -> %.4f, vel %.4f, mouse %ld, add %.4f, travel %.4f, %s web of %d, factor %.2f, "
            "stick %.3f, [G+1854] %.2f, dt %.4f, facing %.0f lean %.2f\n", now, was, pos,
            *reinterpret_cast<double*>(claw + 0x38), dx, add, g_travel, closed ? "closed" : "open", lanes, double(factor),
            double(*reinterpret_cast<float*>(g + 0x108)), double(*reinterpret_cast<float*>(g + 0x1854)), dt,
            double(*reinterpret_cast<float*>(claw + 0x49c)), double(*reinterpret_cast<float*>(claw + 0x498)));
      }
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_travel = 0;
  }
}

// In place of the claw update's "fld [ebx+20h] / fadd [ebx+38h] / fstp [ebx+20h]" (called; 4 nops after the call):
// the same, then ClawMouseC(ebx). Every general and xmm register and the flags kept; the x87 stack as it was.
__declspec(naked) void ClawStub() {
  __asm {
    fld qword ptr [ebx + 0x20]
    fadd qword ptr [ebx + 0x38]
    fstp qword ptr [ebx + 0x20]
    pushfd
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
    push ebx
    call ClawMouseC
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
    popfd
    ret
  }
}

void PatchClawStep() {
  // (Relative to the exe's base: with save states off the game is not at 0x400000 - the mouse did nothing there
  // until 2026-12-12. ClawMove reads only offsets from the game's own pointers.)
  BYTE* const site = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr)) + (0x41a21f - 0x400000);
  static const BYTE kStep[9] = {0xDD, 0x43, 0x20, 0xDC, 0x43, 0x38, 0xDD, 0x5B, 0x20};
  if (std::memcmp(site, kStep, sizeof(kStep)) != 0) {
    Log("spinner / mouse: claw step not found - not patched\n");
    return;
  }
  BYTE patch[9] = {0xE8, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90};
  const int32_t rel = int32_t(reinterpret_cast<uintptr_t>(&ClawStub) - (uintptr_t(site) + 5));
  std::memcpy(patch + 1, &rel, 4);
  DWORD old = 0;
  VirtualProtect(site, sizeof(patch), PAGE_EXECUTE_READWRITE, &old);
  std::memcpy(site, patch, sizeof(patch));
  VirtualProtect(site, sizeof(patch), old, &old);
  FlushInstructionCache(GetCurrentProcess(), site, sizeof(patch));
  Log("spinner / mouse: claw step patched\n");
}

DWORD GameState(XINPUT_STATE* out) {
  XINPUT_STATE st;
  // Pad 1 is always reported connected (idle without a pad): the game asks once at its start and, told "not
  // connected", never again - SDL's pads (a DualSense) come only after the first Present, so they never reached it
  // (owner, 2026-12-04). Also every session starts alike, pad or none (save states).
  if (!ReadPad(&st)) {
    static const bool old = std::getenv("TXKPC_TEST_OLD_CONNECT") != nullptr;   // (test: "not connected" as before)
    if (old) return ERROR_DEVICE_NOT_CONNECTED;
    std::memset(&st, 0, sizeof(st));
  }
  const WORD w = st.Gamepad.wButtons;
  uint32_t held = HeldBits(st.Gamepad) | controls::Held(nullptr);   // (pad + the keys bound in the menu)
  g_latch &= held;
  held &= ~g_latch;
  XINPUT_GAMEPAD g = st.Gamepad;
  g.wButtons = w & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT);
  g.bLeftTrigger = g.bRightTrigger = 0;
  const bool blank = g_menu_request || g_vr_menu_open;
  if (blank) {
    held = 0;
    g.wButtons = 0;
    g.sThumbLX = g.sThumbLY = g.sThumbRX = g.sThumbRY = 0;
  }
  bool vr_lb = false;
  if (g_vr) {   // LB: the bridge's recentre (it takes LB away from the game); what LB is bound to moves to RB
    constexpr uint32_t kLB = 1u << 4, kRB = 1u << 5;   // (HeldBits order: a b x y lb rb ...)
    vr_lb = (held & kLB) != 0;
    bool rb_free = true;
    for (int f = 1; f < kFnCount; ++f) rb_free = rb_free && !controls::FnHeld(kRB, f);
    const bool rb = (held & kRB) != 0;
    held &= ~kLB;
    if (rb_free) held = (held & ~kRB) | (rb ? kLB : 0);
  }
  const uint32_t mouse = blank ? 0 : MouseFns();   // (the mouse's buttons, with the pad's)
  auto fn_held = [&](int f) { return controls::FnHeld(held, f) || (mouse & (1u << f)) != 0; };
  if (fn_held(kFire)) g.wButtons |= XINPUT_GAMEPAD_A;
  if (fn_held(kZap)) g.wButtons |= XINPUT_GAMEPAD_B;
  if (fn_held(kX)) g.wButtons |= XINPUT_GAMEPAD_X;
  if (fn_held(kY)) g.wButtons |= XINPUT_GAMEPAD_Y;
  if (fn_held(kStart)) g.wButtons |= XINPUT_GAMEPAD_START;
  if (fn_held(kOptions)) g.wButtons |= XINPUT_GAMEPAD_BACK;
  if (fn_held(kJump)) g.bRightTrigger = 255;
  if (fn_held(kHold)) g.bLeftTrigger = 255;
  if (!blank) {   // the movement keys as the d-pad
    if (controls::DirHeld(controls::kUp)) g.wButtons |= XINPUT_GAMEPAD_DPAD_UP;
    if (controls::DirHeld(controls::kDown)) g.wButtons |= XINPUT_GAMEPAD_DPAD_DOWN;
    if (controls::DirHeld(controls::kLeft)) g.wButtons |= XINPUT_GAMEPAD_DPAD_LEFT;
    if (controls::DirHeld(controls::kRight)) g.wButtons |= XINPUT_GAMEPAD_DPAD_RIGHT;
  }
  if (!blank && !g_vr) FovOnDpad(g);   // (VR: the headset's own field of view)
  if (!blank) WarpSteer(g);
  if (vr_lb && !blank) g.wButtons |= XINPUT_GAMEPAD_LEFT_SHOULDER;
  if (g_presents < g_inject_until) g.wButtons |= g_inject;   // (VR: the helper's own Start / Back for the game)
  if (std::memcmp(&g, &g_last_out, sizeof(g)) != 0) ++g_packet;
  g_last_out = g;
  out->dwPacketNumber = g_packet;
  out->Gamepad = g;
  return ERROR_SUCCESS;
}

// ---- the prompts: Back / Select -> LB (fixed strings in the exe, shortened in place) ----
void PatchPrompts() {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  const size_t size = nt->OptionalHeader.SizeOfImage;
  const std::string key = g_vr ? "RB" : "LB";   // (VR: LB recentres the view)
  const struct { const char* from; std::string to; } kText[] = {
      {"~9909PRESS _1START ~9909TO RESUME OR _3SELECT ~9909TO QUIT", "~9909PRESS _1START ~9909TO RESUME OR _3" + key + " ~9909TO QUIT"},
      {"~9999PRESS SELECT TO CHANGE MODE", "~9999PRESS " + key + " TO CHANGE MODE"},
      {"BACK: OPTIONS  Y: QUIT", key + ": OPTIONS  Y: QUIT"},
      // (not the "<Circle> button Back" help lines: there Back means going back, with Circle = B)
  };
  for (const auto& t : kText) {
    const size_t n = std::strlen(t.from) + 1;   // with its 0: the whole string, not a part of a longer one
    int done = 0;
    for (size_t i = 0; i + n <= size; ++i) {
      if (base[i] != BYTE(t.from[0]) || std::memcmp(base + i, t.from, n) != 0) continue;
      if (i > 0 && base[i - 1] >= 0x20 && base[i - 1] < 0x7f) continue;   // (the tail of a longer string)
      MEMORY_BASIC_INFORMATION mi;
      if (!VirtualQuery(base + i, &mi, sizeof(mi)) || mi.State != MEM_COMMIT) continue;
      DWORD old;
      if (!VirtualProtect(base + i, n, PAGE_READWRITE, &old)) continue;
      std::memset(base + i, 0, n);
      std::memcpy(base + i, t.to.data(), t.to.size());
      VirtualProtect(base + i, n, old, &old);
      ++done;
      i += n - 1;
    }
    Log("prompt \"%s\": %d\n", t.from, done);
  }
}

// ---- imports of the exe ----
void** FindImport(const char* dll, const char* name) {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir.VirtualAddress) return nullptr;
  for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; ++d) {
    if (_stricmp(reinterpret_cast<char*>(base + d->Name), dll) != 0) continue;
    auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
    auto* iat = reinterpret_cast<IMAGE_THUNK_DATA*>(base + d->FirstThunk);
    for (; names->u1.AddressOfData; ++names, ++iat) {
      if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) {   // ("#2": by ordinal - the game's XInputGetState)
        if (name[0] == '#' && IMAGE_ORDINAL(names->u1.Ordinal) == unsigned(std::atoi(name + 1)))
          return reinterpret_cast<void**>(&iat->u1.Function);
        continue;
      }
      auto* ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
      if (std::strcmp(reinterpret_cast<char*>(ibn->Name), name) == 0) return reinterpret_cast<void**>(&iat->u1.Function);
    }
  }
  return nullptr;
}
bool HookImport(const char* dll, const char* name, void* fn, void** orig) {
  void** slot = FindImport(dll, name);
  if (!slot) return false;
  DWORD old;
  VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old);
  *orig = *slot;
  *slot = fn;
  VirtualProtect(slot, sizeof(void*), old, &old);
  return true;
}

// ---- the game's XInputGetState import, pointed at GameGetState (below), not at this DLL's export: Steam's overlay
// (Steam Input on) diverts the XInputGetState of every XInput DLL in the game to its own pad - ours too - so under
// Steam the game read the raw pad: Back opened our menu AND the game's options, LB was the demo's own LB (owner,
// 2026-12-04, Steam Controller; the log: our export counted 1 call in 4658 frames, 2000 by frame 2232 without Steam).
// Our own reads (RealGetState: the system DLL) still get Steam's virtual pad. Checked every Present (KeepImport).
DWORD WINAPI GameGetState(DWORD user, XINPUT_STATE* state);
void** g_xi_slot = nullptr;
namespace arena { void MusicReport(); }
// (TXKPC_TEST_STEAM_DETOUR=1, tests: our export diverted to the raw pad, as Steam's overlay does)
DWORD WINAPI RawGetState(DWORD user, XINPUT_STATE* state) {
  if (user != 0) return ERROR_DEVICE_NOT_CONNECTED;
  bool ReadPad(XINPUT_STATE*);
  ReadPad(state);
  return ERROR_SUCCESS;
}
void TestSteamDetour(void* exported) {
  BYTE jmp[5] = {0xE9};
  const int32_t rel = int32_t(reinterpret_cast<BYTE*>(&RawGetState) - (static_cast<BYTE*>(exported) + 5));
  std::memcpy(jmp + 1, &rel, 4);
  DWORD old;
  if (VirtualProtect(exported, 5, PAGE_EXECUTE_READWRITE, &old)) {
    std::memcpy(exported, jmp, 5);
    VirtualProtect(exported, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), exported, 5);
    Log("test: our XInputGetState export diverted to the raw pad (as Steam)\n");
  }
}
void* g_detour_later = nullptr;   // (tests: the Steam-like diversion, from Present 300)
void TestSteamDetour(void* exported);
void KeepImport() {
  if (g_detour_later && g_presents >= 300) {
    TestSteamDetour(g_detour_later);
    g_detour_later = nullptr;
  }
  if (!g_xi_slot) return;
  if (*g_xi_slot == reinterpret_cast<void*>(&GameGetState)) return;
  static int told = 0;
  if (told++ < 3) Log("XInputGetState import was %p: set back to ours\n", *g_xi_slot);
  DWORD old;
  if (VirtualProtect(g_xi_slot, sizeof(void*), PAGE_READWRITE, &old)) {
    *g_xi_slot = reinterpret_cast<void*>(&GameGetState);
    VirtualProtect(g_xi_slot, sizeof(void*), old, &old);
  }
}

#include "probe.h"
#include "arena.h"
#include "probe_d3d.h"
#include "probe_topo.h"

// ---- research: the camera (TXKPC_CAMLOG=n: every n Presents). The game object is [0x59381c] (the camera code at
// 0x4339eb: camera x = (G+0x70 * P+0xa4 + G+0x719c * G+0x1838) * G+0x7198, y alike with 0x74 / 0xa8 / 0x1840 minus a
// constant, z = G+0x78 + G+0x1848; P = [G+0x944]) - the fixed-base copy only (absolute addresses).
void CamLog() {
  static const int every = std::getenv("TXKPC_CAMLOG") ? std::atoi(std::getenv("TXKPC_CAMLOG")) : 0;
  if (every <= 0 || g_presents % every) return;
  if (reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) != 0x400000) return;
  __try {
    auto* g = GameObj();
    if (!g) return;
    auto f = [&](BYTE* b, int o) { return *reinterpret_cast<float*>(b + o); };
    auto d = [&](BYTE* b, int o) { return *reinterpret_cast<double*>(b + o); };
    BYTE* pl = *reinterpret_cast<BYTE**>(g + 0x944);
    Log("cam %llu: f70 %.4f f74 %.4f f78 %.4f w719c %.4f s7198 %.4f c1838 %.4f c1840 %.4f c1848 %.4f | cam %.4f %.4f %.4f"
        " | P %p a4 %.4f a8 %.4f\n",
        (unsigned long long)g_presents, f(g, 0x70), f(g, 0x74), f(g, 0x78), f(g, 0x719c), f(g, 0x7198), d(g, 0x1838),
        d(g, 0x1840), d(g, 0x1848), f(g, 0x71a0), f(g, 0x71a4), f(g, 0x71a8), pl, pl ? f(pl, 0xa4) : 0.f,
        pl ? f(pl, 0xa8) : 0.f);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

// ---- the camera (2026-12-04; owner + a player: the claw left the screen on big webs - levels 5 and 9 - and "the
// camera is too tight: an FOV slider?"). Traced in both games (NOTES.md "VITA CAMERA TRACED"): the PS Vita's camera
// code and numbers are the demo's, but for one line - the demo lowers the eye by 0.2 (0x433a52: fld eye y; fsub
// [0x519c10] at 0x433a58; the look target follows it), which lifts the picture: the claw left the bottom of the screen
// on big webs. "Camera: PS Vita" (camera_follow = 1, the default; the key kept from v1.5.0) takes that fsub out (6
// NOPs, put back for "Original (VR demo)"); written at each Present, so the menu changes it at once.
// The view: in monitor mode the screen's projection is the desktop "eye" the VR code renders through: 0x47ed40
// (fastcall: view out, projection out, a flag; 45 degrees vertical, the window's aspect), called at 0x433c57 and
// 0x435964. The game's own per-pass projections (0x43bc10 at 0x433db5 ...) did NOT change the picture (tested). After
// it, HookEyeMat widens the view: (1) with the PS Vita camera, a screen narrower than 16:9 (the Deck's 16:10, 4:3)
// keeps the Vita's 16:9 width of view (the height grows); (2) the menu's "Field of view" (setting fov, degrees vertical
// at 16:9; 45 = as made) scales the view's size by tan(fov / 2) / tan(22.5 deg). The score / level texts are in the 3D
// scene (a VR game): they get smaller with it.
// v1.5.0's camera_follow = 1 raised the per-level follow fraction (record +0xa8) to 1.4 in three records while the
// claw was in the lower half; save states from then may hold it: put back (FixFollow).
constexpr float kVitaAspect = 16.f / 9.f;
float g_eye_k = 1, g_eye_aspect = 16.0f / 9;   // the FOV factor HookEyeMat applied last + the aspect (for the HUD)
float g_fov_tan_scale = 1;   // tan(fov / 2) / tan(22.5 deg) from the menu's Field of view
bool g_vita_camera = true;
using EyeMatFn = void(__fastcall*)(float* view, float* proj, int flag);
EyeMatFn g_real_eye_mat = nullptr;

// After the game's 0x47ed40 made the desktop eye's view and projection (D3D-style perspective: [0] = 1 / (tan x
// aspect), [5] = 1 / tan of the vertical half angle): widen it.
void __fastcall HookEyeMat(float* view, float* proj, int flag) {
  g_real_eye_mat(view, proj, flag);
  if (!(proj[0] > 0.01f && proj[5] > 0.01f)) return;
  const float aspect = proj[5] / proj[0];
  float k = g_fov_tan_scale;   // how much larger tan(half angle) becomes
  if (g_vita_camera && aspect < kVitaAspect - 0.001f) k *= kVitaAspect / aspect;
  static float logged_aspect = 0, logged_k = 0;
  static int logs = 0;
  if ((aspect != logged_aspect || k != logged_k) && logs < 20) {
    ++logs;
    logged_aspect = aspect;
    logged_k = k;
    Log("camera: eye projection aspect %.4f, vertical fov %.2f -> %.2f deg\n", aspect,
        2 * std::atan(1 / proj[5]) * 57.29578f, 2 * std::atan(k / proj[5]) * 57.29578f);
  }
  g_eye_k = k;
  g_eye_aspect = aspect;
  if (k == 1) return;
  proj[0] /= k;
  proj[5] /= k;
}

// ---- the HUD (owner, 2026-12-04: "quite far into the centre ... moves in with FOV changes; always eg 15% from the
// edge, even when we change FOV"). The score / lives / PURE MODE / LEVEL texts are a pass of their own (0x434a60: its
// view into the renderer's pass block +0x918, then its projection 0x43bc10 called at 0x434abb; the texts follow from
// 0x434b05, fixed positions such as "LEVEL %d" at 0x434be1). On screen it goes through the desktop eye like the rest,
// so our FOV shrinks it towards the centre. After that call its view's x and y rows are scaled by g_eye_k (the FOV
// undone: the HUD as made at 45 deg) x a spread from the centre that puts its outer edges g_hud_edge from the
// screen's edges. As made (measured, 45 deg, 16:9): left edge (the lives boxes) 17.2% in = x 0.656, top (PURE MODE)
// and bottom (LEVEL) 16% = y 0.68; x grows on screens narrower than 16:9 (x 0.656 x (16/9) / aspect). The texts grow
// by the same spread (1.07 / 1.03 for 15%).
using PassProjFn = float*(__cdecl*)(float, float, float, float);
PassProjFn g_real_pass_proj = nullptr;
constexpr float kHudX = 0.656f, kHudY = 0.68f;
float g_hud_edge = 0.10f;   // setting hud_edge (percent); 0 = where the game puts it (FOV still undone)
float* __cdecl HookHudProj(float a, float b, float c, float d) {
  float* r = g_real_pass_proj(a, b, c, d);
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  BYTE* rend = *reinterpret_cast<BYTE**>(base + (0x593824 - 0x400000));
  float sx = 1, sy = 1;
  if (g_hud_edge > 0) {
    sx = (1 - 2 * g_hud_edge) / (kHudX * (16.0f / 9) / g_eye_aspect);
    sy = (1 - 2 * g_hud_edge) / kHudY;
  }
  sx *= g_eye_k;
  sy *= g_eye_k;
  if (rend && (sx != 1 || sy != 1)) {
    const int e = *reinterpret_cast<int*>(rend + 0x20e8);
    auto* view = reinterpret_cast<float*>(
        rend + (((*reinterpret_cast<int*>(rend + e * 4 + 0x20d8) + e * 8) * 3) << 6) + 0x918);
    for (int i = 0; i < 4; ++i) view[i] *= sx;       // row x
    for (int i = 4; i < 8; ++i) view[i] *= sy;       // row y
  }
  return r;
}

// ---- keep the claw in view (owner, 2026-12-04: "always keep the claw onscreen within ~5% of the edge"). Measured
// (NOTES.md "CLAW MARGIN"): the playfield is drawn through eye projection x eye view (0x47ed40's outputs, after our
// FOV) x the playfield pass's look-at (eye G+0x71a0..a8, target = eye x record +0xac / +0xb0 at z = G+0x78 + G+0x1848
// + 6, up (0, -1, 0); 0x4340fc). The web's near rim is a table of doubles (x, y, z) at G+0x960 + 24 x vertex (the
// claw's draw code 0x414500 reads it); the claw = player ([G+0x680]) +0x20, a double: vertex index + fraction, and it
// spans one lane from there. Each game frame (the call at 0x433c57, after the eye and target are made, before every
// pass) the claw's span - pushed out from the web's centre by kClawOut, the claw stands proud of the rim - is
// projected; if a point is outside the inner (1 - 2 x margin) of the screen, eye and target move together (a pure
// sideways shift of the camera) by just enough. Frames the bridge draws again between game ticks skip the game's eye
// code (0x4339e3), so the eye still holds our last shift: taken out first (g_shift).
// Measured against the drawn claw (60 shots, both cameras): it reaches 1.18 x the rim distance out from the web's
// centre and its arms 20% of a lane past each lane edge; with these it stayed inside the computed box in every one.
constexpr double kClawOut = 1.2, kClawSpread = 0.2;
struct Shift { bool on = false; float wrote_x = 0, wrote_y = 0, dx = 0, dy = 0; } g_shift;

struct Mat4 { double m[16]; };
Mat4 Mul(const Mat4& a, const Mat4& b) {
  Mat4 r{};
  for (int i = 0; i < 4; ++i)
    for (int j = 0; j < 4; ++j) {
      double s = 0;
      for (int k = 0; k < 4; ++k) s += a.m[i * 4 + k] * b.m[k * 4 + j];
      r.m[i * 4 + j] = s;
    }
  return r;
}
Mat4 FromFloats(const float* f) { Mat4 r; for (int i = 0; i < 16; ++i) r.m[i] = f[i]; return r; }
// The game's look-at (0x43b9f0): rows x = up x z, y = z x x, z = (target - eye) normalised; column vectors.
Mat4 LookAt(const double e[3], const double t[3]) {
  double z[3] = {t[0] - e[0], t[1] - e[1], t[2] - e[2]};
  double l = std::sqrt(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]);
  for (double& v : z) v /= l;
  const double up[3] = {0, -1, 0};
  double x[3] = {up[1] * z[2] - up[2] * z[1], up[2] * z[0] - up[0] * z[2], up[0] * z[1] - up[1] * z[0]};
  l = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
  for (double& v : x) v /= l;
  const double y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
  Mat4 r{};
  const double* rows[3] = {x, y, z};
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) r.m[i * 4 + j] = rows[i][j];
    r.m[i * 4 + 3] = -(rows[i][0] * e[0] + rows[i][1] * e[1] + rows[i][2] * e[2]);
  }
  r.m[15] = 1;
  return r;
}
// Screen position (-1 .. 1, y up) of a world point; false behind the eye.
bool Project(const Mat4& m, const double p[3], double* sx, double* sy) {
  const double w = m.m[12] * p[0] + m.m[13] * p[1] + m.m[14] * p[2] + m.m[15];
  if (w < 0.05) return false;
  *sx = (m.m[0] * p[0] + m.m[1] * p[1] + m.m[2] * p[2] + m.m[3]) / w;
  *sy = (m.m[4] * p[0] + m.m[5] * p[1] + m.m[6] * p[2] + m.m[7]) / w;
  return true;
}

double g_margin = 0.05;   // of the screen's width / height at each edge; 0 = off

// The claw's span on the web (pushed outward), up to 3 points; false outside play or when unreadable.
double g_claw_centre[3] = {0, 0, 0};   // (the web's centre, for the test log)
// In play: a level running, not paused, not the title / the game's menus (the claw margin's test, measured for it).
bool InPlayNow() {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  BYTE* g = GameObj();
  if (!g) return false;
  __try {
    return (*reinterpret_cast<uint32_t*>(g + 0x64) & 0xff) == 0 && !*reinterpret_cast<void**>(g + 0x70c8) &&
           *reinterpret_cast<void**>(g + 0x680) && *reinterpret_cast<void**>(g + 0x944);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

int ClawPoints(BYTE* g, double pts[3][3]) {
  __try {
    if ((*reinterpret_cast<uint32_t*>(g + 0x64) & 0xff) != 0 || *reinterpret_cast<void**>(g + 0x70c8)) return 0;
    BYTE* rec = *reinterpret_cast<BYTE**>(g + 0x944);
    BYTE* player = *reinterpret_cast<BYTE**>(g + 0x680);
    if (!rec || !player) return 0;
    const int n = *reinterpret_cast<int*>(rec);
    if (n < 3 || n > 64) return 0;
    const double pos = *reinterpret_cast<double*>(player + 0x20);
    if (!(pos > -1e6 && pos < 1e6)) return 0;
    auto vert = [&](int k) { return reinterpret_cast<double*>(g + 0x960 + 24 * (((k % n) + n) % n)); };
    double c[3] = {0, 0, 0};
    for (int k = 0; k < n; ++k)
      for (int a = 0; a < 3; ++a) c[a] += vert(k)[a] / n;
    for (int a = 0; a < 3; ++a) g_claw_centre[a] = c[a];
    const int i = int(std::floor(pos));
    const double f = pos - i;
    const double ts[3] = {0, 0.5, 1};
    for (int s = 0; s < 3; ++s) {
      const int k = i + int(std::floor(f + ts[s]));
      const double u = f + ts[s] - std::floor(f + ts[s]);
      const double* a = vert(k);
      const double* b = vert(k + 1);
      for (int j = 0; j < 3; ++j) {
        const double v = a[j] + (b[j] - a[j]) * u;
        pts[s][j] = j < 2 ? c[j] + (v - c[j]) * kClawOut : v;
      }
      if (!(std::abs(pts[s][0]) < 100 && std::abs(pts[s][1]) < 100)) return 0;
    }
    double e0[3], e2[3];   // the arms past the lane's edges
    for (int j = 0; j < 3; ++j) {
      e0[j] = pts[0][j] + (pts[0][j] - pts[2][j]) * kClawSpread;
      e2[j] = pts[2][j] + (pts[2][j] - pts[0][j]) * kClawSpread;
    }
    for (int j = 0; j < 3; ++j) { pts[0][j] = e0[j]; pts[2][j] = e2[j]; }
    return 3;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

// Softness (owner, 2026-12-04: "a marked switch in modes when we move the camera directly ... a lot softer"): the
// camera starts easing in kSoftZone (screen units) inside the line and the claw is squeezed towards the line
// (lim_in + k tanh(x / k): no kink where it starts, never past the line); and the shift itself glides (kGlide s time
// constant, by the clock), also back to nothing when the claw leaves the zone or play stops.
constexpr double kSoftZone = 0.2, kGlide = 0.35;
double g_glide[2] = {0, 0};
LARGE_INTEGER g_glide_at{};

// ---- the green path's camera (2026-12-07; owner: "the camera tracks the player ... riding the wall of the tube, it
// makes it hard to actually see that wall; ideally centred in the tube"). Bonus rounds have a camera of their own
// (0x435830; the main one at 0x4339eb does not run): look-at 0x47cb00 (stdcall: renderer, eye, target, up) called at
// 0x435c61. Measured (TXKPC_TUBELOG): eye = (sin a, cos a, 0) = ON the wall at the player's angle (path radius 1.2),
// target (0, cos a, 6), up (0, -1, 0). "Green path camera" moves eye x / y and target y towards the axis, to
// g_tube_eye of the way out (tube_camera = 1, default: 0.4 - the tube looks centred and the ship stays well inside
// the screen; 2 = 0, on the axis: the whole tube, the ship near the top edge; 0 = Original, as made; compared in
// logs\tube\cmp.png), gliding in over kTubeGlide s at the round's start. The rings round (kind 0) is left alone.
// Monitor mode only. TXKPC_TUBE_EYE=<f> (test) overrides the fraction.
bool g_tube_centre = true;
double g_tube_eye = 0.4;
constexpr double kTubeGlide = 0.5;
double g_tube_k = 0;
LARGE_INTEGER g_tube_at{};
using LookAtFn = void(__stdcall*)(void*, float, float, float, float, float, float, float, float, float);
LookAtFn g_real_look_at = nullptr;
void __stdcall HookBonusLookAt(void* r, float a0, float a1, float a2, float a3, float a4, float a5, float a6, float a7,
                               float a8) {
  static const char* test_eye = std::getenv("TXKPC_TUBE_EYE");
  const double eye = test_eye ? std::atof(test_eye) : g_tube_eye;
  bool path = false;
  __try {
    BYTE* g = GameObj();
    BYTE* b = g ? *reinterpret_cast<BYTE**>(g + 0x70c8) : nullptr;
    path = g_tube_centre && b && *reinterpret_cast<int*>(b + 0xc) == 1;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
  LARGE_INTEGER now, freq;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&freq);
  if (!path) {
    g_tube_k = 0;
    g_tube_at.QuadPart = 0;
  } else {
    if (g_tube_at.QuadPart)
      g_tube_k = std::min(1.0, g_tube_k + std::clamp(double(now.QuadPart - g_tube_at.QuadPart) / freq.QuadPart, 0.0,
                                                     0.1) / kTubeGlide);
    g_tube_at = now;
    const double k = g_tube_k * g_tube_k * (3 - 2 * g_tube_k);   // (smooth start and end)
    const float f = float(1 - k * (1 - eye));
    a0 *= f;
    a1 *= f;
    a4 *= f;
  }
  static const int every = std::getenv("TXKPC_TUBELOG") ? std::atoi(std::getenv("TXKPC_TUBELOG")) : 0;
  if (every > 0 && g_presents % every == 0) {
    static uint64_t last = ~0ull;
    if (last != g_presents) {
      last = g_presents;
      Log("tube %llu: %.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f\n", (unsigned long long)g_presents, a0, a1, a2,
          a3, a4, a5, a6, a7, a8);
    }
  }
  g_real_look_at(r, a0, a1, a2, a3, a4, a5, a6, a7, a8);
}

void KeepClawInView(BYTE* frame, const float* view, const float* proj) {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  BYTE* g = GameObj();
  if (!g) return;
  auto& ex = *reinterpret_cast<float*>(g + 0x71a0);
  auto& ey = *reinterpret_cast<float*>(g + 0x71a4);
  auto& tx = *reinterpret_cast<float*>(frame - 0xec);
  auto& ty = *reinterpret_cast<float*>(frame - 0xe8);
  // The game's own eye: our last shift taken out when the game didn't make a new one (a redrawn frame).
  float bx = ex, by = ey;
  if (g_shift.on && ex == g_shift.wrote_x && ey == g_shift.wrote_y) {
    bx -= g_shift.dx;
    by -= g_shift.dy;
  }
  g_shift.on = false;
  BYTE* rec = *reinterpret_cast<BYTE**>(g + 0x944);
  if (!rec) return;
  const float fx = *reinterpret_cast<float*>(rec + 0xac), fy = *reinterpret_cast<float*>(rec + 0xb0);
  tx = bx * fx;   // (as 0x433c0a makes it)
  ty = by * fy;
  ex = bx;
  ey = by;
  // The time since the last frame, for the glide.
  LARGE_INTEGER now, freq;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&freq);
  const double dt = g_glide_at.QuadPart ? std::clamp(double(now.QuadPart - g_glide_at.QuadPart) / freq.QuadPart, 0.0, 0.1)
                                        : 0.0;
  g_glide_at = now;
  const double blend = 1 - std::exp(-dt / kGlide);
  double want[2] = {0, 0};   // the shift wanted now (0 = none)
  double pts[3][3];
  const bool in_play = g_margin > 0 && ClawPoints(g, pts) != 0;
  const double ez = *reinterpret_cast<float*>(g + 0x71a8);
  const double tz = *reinterpret_cast<float*>(g + 0x78) + *reinterpret_cast<double*>(g + 0x1848) + 6.0;
  const Mat4 eye = Mul(FromFloats(proj), FromFloats(view));
  auto span = [&](const double d[2], double lo[2], double hi[2]) {
    const double e3[3] = {bx + d[0], by + d[1], ez}, t3[3] = {bx * fx + d[0], by * fy + d[1], tz};
    const Mat4 m = Mul(eye, LookAt(e3, t3));
    lo[0] = lo[1] = 1e9;
    hi[0] = hi[1] = -1e9;
    for (auto& p : pts) {
      double sc[2];
      if (!Project(m, p, &sc[0], &sc[1])) return false;
      for (int k = 0; k < 2; ++k) { lo[k] = std::min(lo[k], sc[k]); hi[k] = std::max(hi[k], sc[k]); }
    }
    return true;
  };
  const double lim = 1 - 2 * g_margin;
  const double zone = std::min(kSoftZone, lim * 0.5), lim_in = lim - zone;
  double lo0[2], hi0[2];
  const double none[2] = {0, 0};
  if (in_play && span(none, lo0, hi0)) {
    // Where each edge of the claw's span should be: squeezed softly towards the line once inside the zone.
    auto squeeze = [&](double v) { return v <= lim_in ? v : lim_in + zone * std::tanh((v - lim_in) / zone); };
    double goal[2];
    bool act[2] = {false, false};
    for (int k = 0; k < 2; ++k) {
      if (hi0[k] - lo0[k] > 2 * lim) { goal[k] = 0; act[k] = true; continue; }   // (wider than the screen: centred)
      if (hi0[k] > lim_in) { goal[k] = squeeze(hi0[k]) - hi0[k]; act[k] = true; }
      else if (lo0[k] < -lim_in) { goal[k] = -squeeze(-lo0[k]) - lo0[k]; act[k] = true; }
    }
    // The shift that moves the span by goal on screen (Newton steps: the rate is measured each time).
    double d[2] = {0, 0};
    for (int iter = 0; iter < 4 && (act[0] || act[1]); ++iter) {
      double lo[2], hi[2];
      if (!span(d, lo, hi)) break;
      for (int k = 0; k < 2; ++k) {
        if (!act[k]) continue;
        const double moved = hi0[k] - lo0[k] > 2 * lim ? (hi[k] + lo[k]) / 2 - goal[k]
                                                       : (hi0[k] > lim_in ? hi[k] - hi0[k] : lo[k] - lo0[k]);
        const double target = hi0[k] - lo0[k] > 2 * lim ? -(hi0[k] + lo0[k]) / 2 : goal[k];
        const double miss = hi0[k] - lo0[k] > 2 * lim ? -((hi[k] + lo[k]) / 2) : target - moved;
        if (std::abs(miss) < 1e-4) continue;
        const double eps = 0.01;
        double d2[2] = {d[0], d[1]};
        d2[k] += eps;
        double lo2[2], hi2[2];
        if (!span(d2, lo2, hi2)) break;
        const double rate = ((hi2[k] + lo2[k]) - (hi[k] + lo[k])) / 2 / eps;
        if (std::abs(rate) < 1e-3) break;
        d[k] += miss / rate;
      }
    }
    want[0] = std::clamp(d[0], -3.0, 3.0);
    want[1] = std::clamp(d[1], -3.0, 3.0);
  }
  for (int k = 0; k < 2; ++k) g_glide[k] += (want[k] - g_glide[k]) * blend;
  if (std::abs(g_glide[0]) < 1e-5 && std::abs(g_glide[1]) < 1e-5) { g_glide[0] = g_glide[1] = 0; return; }
  const double d[2] = {g_glide[0], g_glide[1]};
  // (tests: TXKPC_CLAWLOG=N logs the span on screen each Nth Present)
  static const int trace = std::getenv("TXKPC_CLAWLOG") ? std::max(1, std::atoi(std::getenv("TXKPC_CLAWLOG"))) : 0;
  if (trace && in_play && g_presents % trace == uint64_t(trace - 1)) {
    double lo[2], hi[2];
    if (span(d, lo, hi))
      Log("claw %llu: x %.3f .. %.3f  y %.3f .. %.3f  shift %.3f %.3f  wanted %.3f %.3f\n",
          (unsigned long long)g_presents + 1, lo[0], hi[0], lo[1], hi[1], d[0], d[1], want[0], want[1]);
  }
  ex = float(bx + d[0]);
  ey = float(by + d[1]);
  tx = float(bx * fx + d[0]);
  ty = float(by * fy + d[1]);
  g_shift = {true, ex, ey, float(d[0]), float(d[1])};
}

// The game's frame (0x433c57): the eye (G+0x71a0 / 0x71a4) and the look target (the caller's ebp-0xec / -0xe8; ebp
// = view + 0x1bc) are made by now; every pass after uses them.
void __fastcall HookEyeMatPlay(float* view, float* proj, int flag) {
  HookEyeMat(view, proj, flag);
  KeepClawInView(reinterpret_cast<BYTE*>(view) + 0x1bc, view, proj);
}

// A rel32 call at `at` (exe address) to `target`, pointed at `to`.
bool RedirectCall(uintptr_t at, uintptr_t target, void* to) {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  BYTE* call = base + (at - 0x400000);
  BYTE* want = base + (target - 0x400000);
  __try {
    if (call[0] != 0xe8 || call + 5 + *reinterpret_cast<int32_t*>(call + 1) != want) return false;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
  DWORD old;
  if (!VirtualProtect(call + 1, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
  *reinterpret_cast<int32_t*>(call + 1) = int32_t(reinterpret_cast<BYTE*>(to) - (call + 5));
  VirtualProtect(call + 1, 4, old, &old);
  FlushInstructionCache(GetCurrentProcess(), call, 5);
  return true;
}

void ReadCameraSettings() {
  g_vita_camera = settings::Num("camera_follow", 1) != 0;
  const double fov = std::clamp(settings::Num("fov", 40), kFovMin, kFovMax);
  g_fov_tan_scale = float(std::tan(fov * 3.14159265358979 / 360) / std::tan(22.5 * 3.14159265358979 / 180));
  g_hud_edge = float(std::clamp(settings::Num("hud_edge", 10), 0.0, 30.0) / 100);
  g_margin = std::clamp(settings::Num("claw_margin", 5), 0.0, 20.0) / 100;
  g_warp_vita = settings::Num("warp_steer", 1) != 0;
  g_warp_drift = settings::Num("warp_steer", 1) == 1;
  g_tube_centre = settings::Num("tube_camera", 1) != 0;
  g_tube_eye = settings::Num("tube_camera", 1) == 2 ? 0.0 : 0.4;
}

void InstallCamera() {
  ReadCameraSettings();
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  g_real_eye_mat = reinterpret_cast<EyeMatFn>(base + (0x47ed40 - 0x400000));
  int n = 0;
  n += RedirectCall(0x433c57, 0x47ed40, reinterpret_cast<void*>(&HookEyeMatPlay));
  n += RedirectCall(0x435964, 0x47ed40, reinterpret_cast<void*>(&HookEyeMat));
  g_real_look_at = reinterpret_cast<LookAtFn>(base + (0x47cb00 - 0x400000));
  if (!RedirectCall(0x435c61, 0x47cb00, reinterpret_cast<void*>(&HookBonusLookAt))) Log("camera: bonus hook FAILED\n");
  g_real_pass_proj = reinterpret_cast<PassProjFn>(base + (0x43bc10 - 0x400000));
  if (!RedirectCall(0x434abb, 0x43bc10, reinterpret_cast<void*>(&HookHudProj))) Log("camera: HUD hook FAILED\n");
  Log("camera: %d of 2 eye matrix calls hooked\n", n);
}

void FixFollow(BYTE* base) {
  struct Rec { uintptr_t at; float y; };
  static const Rec kRecs[] = {{0x52d600, 0.8f}, {0x52d6f8, 0.8f}, {0x52d7f0, 1.1f}};
  for (const Rec& r : kRecs) {
    auto* v = reinterpret_cast<float*>(base + (r.at - 0x400000) + 0xa8);
    if (*v != 1.4f) continue;
    DWORD old;
    if (VirtualProtect(v, 4, PAGE_READWRITE, &old)) {
      *v = r.y;
      VirtualProtect(v, 4, old, &old);
    }
  }
}

// Each Present: the menu's choices, the eye offset in or out.
void ApplyCamera() {
  BYTE kFsub[6] = {0xdc, 0x25, 0, 0, 0, 0};   // fsub qword ptr [0x519c10], as loaded
  const uint32_t fsub_operand = GameOperand(0x519c10);
  std::memcpy(kFsub + 2, &fsub_operand, 4);
  static const BYTE kNops[6] = {0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  ReadCameraSettings();
  FixFollow(base);
  BYTE* at = base + (0x433a58 - 0x400000);
  const BYTE* want = g_vita_camera ? kNops : kFsub;
  if (std::memcmp(at, want, 6) == 0) return;
  if (std::memcmp(at, g_vita_camera ? kFsub : kNops, 6) != 0) {   // not the demo's code: leave it
    static bool told = false;
    if (!told) Log("camera: unexpected bytes at 00433a58: left alone\n");
    told = true;
    return;
  }
  DWORD old;
  if (!VirtualProtect(at, 6, PAGE_EXECUTE_READWRITE, &old)) return;
  std::memcpy(at, want, 6);
  VirtualProtect(at, 6, old, &old);
  FlushInstructionCache(GetCurrentProcess(), at, 6);
  Log("camera: %s\n", g_vita_camera ? "PS Vita (eye offset out)" : "original (VR demo)");
}

// ---- the level select: only levels reached ----
// Each level keeps a "restart best" in the save: start bonus (game +0x73a0) and lives - 1 (+0x7530; -1 = not
// reached); a game started on a level begins with that many (0x4314cc). The level select's limit (+0x738c, the
// selection clamped to it at 0x436d4f) is worked out at 0x4385f0 from the levels reached - then the VR demo overwrites
// it with 17 (0x438621), so unreached levels could be picked: "START BONUS 0 - BEGIN WITH 0 LIVES" and a game with -1
// lives (no lives shown, 1-ups seemingly lost; a player's report, 2026-12-05). That store becomes "limit - 1": the
// loop stops ON the first level not reached (measured: a save with levels 1-3 offered level 4, "0 lives"), so the
// furthest level reached is the last one offered (none reached past level 1: level 1 only).
// CHEAT "Unlock all levels" (owner, 2026-12-12: to reach the Ox levels): the limit store becomes 99 (selection is
// 0-based: levels 1 - 100; measured: level 100 "CAPRICIOUS OX" exists and plays), and a level not reached (lives - 1
// = -1 in the array) begins with level 1's lives - read in place at the game's start (0x4314cc) and in the select's
// "BEGIN WITH n LIVES" (0x43678e), never written: the save keeps only what was really reached, and the cheat off is
// the game as before. Its start bonus stays the game's (0 for a level never reached).
bool g_unlock_all = false;
__declspec(naked) void UnlockLivesEax() {   // at 0x4314cc: mov eax, [esi+eax*4+0x7530]
  __asm {
    mov eax, dword ptr [esi + eax*4 + 0x7530]
    test eax, eax
    jns done
    cmp byte ptr [g_unlock_all], 0
    je done
    mov eax, dword ptr [esi + 0x7534]
  done:
    ret
  }
}
__declspec(naked) void UnlockLivesEcx() {   // at 0x43678e: mov ecx, [esi+eax*4+0x7530]
  __asm {
    mov ecx, dword ptr [esi + eax*4 + 0x7530]
    test ecx, ecx
    jns done
    cmp byte ptr [g_unlock_all], 0
    je done
    mov ecx, dword ptr [esi + 0x7534]
  done:
    ret
  }
}
// The 7-byte mov at `at` (the demo's bytes `demo`) becomes a call to `stub` + 2 NOPs (flags: the next instructions
// set their own - a cmp at 0x4314d9, inc at 0x436795).
bool CallPatch7(uintptr_t demo_at, const BYTE (&demo)[7], void* stub, const char* what) {
  BYTE* at = reinterpret_cast<BYTE*>(GameAddr(demo_at));
  BYTE fix[7] = {0xe8, 0, 0, 0, 0, 0x90, 0x90};
  const int32_t rel = int32_t(reinterpret_cast<BYTE*>(stub) - (at + 5));
  std::memcpy(fix + 1, &rel, 4);
  if (std::memcmp(at, fix, 7) == 0) return true;
  if (std::memcmp(at, demo, 7) != 0) {
    Log("%s: unexpected bytes at %08x: left alone\n", what, unsigned(demo_at));
    return false;
  }
  DWORD old;
  if (!VirtualProtect(at, 7, PAGE_EXECUTE_READWRITE, &old)) return false;
  std::memcpy(at, fix, 7);
  VirtualProtect(at, 7, old, &old);
  FlushInstructionCache(GetCurrentProcess(), at, 7);
  return true;
}
// ---- level-end web fill (2026-12-12; a player: "the web shatter at level end is bugged, the web fills come back in").
// The smash 0x4767c0 breaks the fill into shards and clears the web's "intact" flag (G+0x201d), but the fill drawing
// 0x4749c0 (called each frame at 0x434221, push esi; ebx = G) never tests it: once the shards have flown, the solid
// fill is drawn again for the whole fly-down. The PS Vita draws no fill after its smash (its rim ring stays a moment,
// as here: the rings are 0x4756b0, left alone). So the call goes through WebFillGate: flag clear = skip (pop the
// pushed argument, as the callee's ret 4 would). Measured (owner's level-end state, TXKPC_TEST_NOP at 0x434220): with
// the call gone the fill stays away and the game goes on into the next level. Option "Level-end web" (web_fill_gate).
// CORRECTION (owner, level 34 state): the shatter itself is drawn by this same call - the smash sets the web's phase
// +0x1704 to 1 (normal -1; 0x4763e0 / 0x4765a1 / 0x47662b), the flying pieces are the fill's, and the phase goes 3 then
// back to -1 when they are done (measured frames 251 - 571), which is when the whole fill "pops back in". So the call
// is skipped only when the flag is clear AND the phase is back below 0: the shatter plays, the pop-back does not.
uintptr_t g_web_fill_fn = 0;   // the game's 0x4749c0, rebased
bool g_web_fill_gate = true;
BYTE* g_web_obj = nullptr;     // (research: the web the fill drawing was last given)
__declspec(naked) void WebFillGate() {
  __asm {
    mov eax, dword ptr [esp + 4]
    mov dword ptr [g_web_obj], eax
    cmp byte ptr [g_web_fill_gate], 0
    je draw
    cmp byte ptr [ebx + 0x201d], 0
    jne draw
    cmp dword ptr [eax + 0x1704], 0
    jge draw
    ret 4
  draw:
    jmp dword ptr [g_web_fill_fn]
  }
}
void PatchWebFill() {
  g_web_fill_gate = settings::Num("web_fill_gate", 1) != 0;
  static bool done = false;
  if (done) return;
  done = true;
  BYTE* at = reinterpret_cast<BYTE*>(GameAddr(0x434221));
  g_web_fill_fn = GameAddr(0x4749c0);
  if (at[0] != 0xe8 || uintptr_t(at + 5 + *reinterpret_cast<int32_t*>(at + 1)) != g_web_fill_fn) {
    Log("web fill: unexpected bytes at 00434221: left alone\n");
    return;
  }
  const int32_t rel = int32_t(reinterpret_cast<BYTE*>(&WebFillGate) - (at + 5));
  DWORD old;
  if (!VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old)) return;
  std::memcpy(at + 1, &rel, 4);
  VirtualProtect(at, 5, old, &old);
  FlushInstructionCache(GetCurrentProcess(), at, 5);
  Log("web fill: hidden after the level-end smash\n");
}

// ---- Ox death (2026-12-12; a player: "some enemies don't explode when killed, such as the Ox heads: their heads linger a
// bit before disappearing"). An Ox takes three hits (0x467f20): one per horn (each flies off at the player, a real
// obstacle: left as is) and the last for the head, which bursts into shards and puts the Ox in state 0x6f. Its update
// (0x467a60) then only counts +0x128 up by 0.002 a frame and removes it at 1: the head sits there 500 frames (8 s); the
// size terms it sets (+0x12c / +0x130) are multiplied by 0, so nothing animates - unfinished. The PS Vita's hit handler
// (0x8105cb0a) bursts the head and removes the Ox at once (+0x10c = 1). So the 0x6f branch's first 12 bytes (0x467a72:
// fld [esi+128]; fadd [0x519f88]) become: mov byte [esi+10c], 1 (removed, as at its end); pop esi; mov esp, ebp; pop
// ebp; ret. Option "Ox death" (ox_death_pop), live. (Other enemies' 0x6f states run 33 - 125 frames, with animation;
// one more, 0x42c860 (vtable 0x513424), also runs 500 frames but grows - not changed.)
// The bugger (vtable 0x513544, research 2026-12-12) dies the same way: a particle burst (0x43e260), then state 0x6f
// (0x43e171) whose update (0x43dad0) zeroes the explode shader's size terms (+0x12c / +0x130; drawn at 0x4346c5 with
// +0x134) and drifts it for 100 frames (+0x128 += 0.01) - a still body for 1.7 s. Same treatment at 0x43daea (14 bytes:
// fld [edi+128]; fld qword [0x519b70]; fadd st1, st0) -> mov byte [edi+10c], 1; pop edi; pop esi; mov esp, ebp; pop
// ebp; ret. The other dying states (flipper, flower, shot, plShot, spinner, git, beamer) set those terms and so blow
// apart on screen: left alone. (The PS Vita has no timed dying state at all: one cmp 0x6f in its eboot, a draw.)
// Each patch: the original bytes (with a 4-byte absolute address at konst_at, rebased at run time) and what replaces
// them. jmp_at >= 0: a rel32 jump at that offset, to the game address jmp_to (rebased with the rest of the module).
struct DeathPatch {
  uintptr_t at;
  BYTE orig[24];
  int konst_at;
  uintptr_t konst;
  int len;
  BYTE pop[24];
  int jmp_at;
  uintptr_t jmp_to;
  const char* name;
};
void PatchDeath(const DeathPatch& d, bool pop) {
  BYTE demo[24], mine[24];
  std::memcpy(demo, d.orig, sizeof(demo));
  std::memcpy(mine, d.pop, sizeof(mine));
  const uint32_t k = uint32_t(GameAddr(d.konst));
  std::memcpy(demo + d.konst_at, &k, 4);
  BYTE* at = reinterpret_cast<BYTE*>(GameAddr(d.at));
  if (d.jmp_at >= 0) {
    const int32_t rel = int32_t(GameAddr(d.jmp_to) - (uintptr_t(at) + d.jmp_at + 5));
    mine[d.jmp_at] = 0xe9;
    std::memcpy(mine + d.jmp_at + 1, &rel, 4);
  }
  const BYTE* want = pop ? mine : demo;
  if (std::memcmp(at, want, d.len) == 0) return;
  if (std::memcmp(at, pop ? demo : mine, d.len) != 0) {
    Log("%s death: unexpected bytes at %08x: left alone\n", d.name, unsigned(d.at));
    return;
  }
  DWORD old;
  if (!VirtualProtect(at, d.len, PAGE_EXECUTE_READWRITE, &old)) return;
  std::memcpy(at, want, d.len);
  VirtualProtect(at, d.len, old, &old);
  FlushInstructionCache(GetCurrentProcess(), at, d.len);
  Log("%s death: %s\n", d.name, pop ? "gone after its burst" : "lingers (2015 beta)");
}
void PatchOxDeath() {
  // mov byte [esi+10c], 1 = c6 86 0c 01 00 00 01 (edi: c6 87 ...); then each function's own epilogue.
  static const DeathPatch kPatches[] = {
      // spaceOx 0x467a72: fld [esi+128]; fadd [k] -> ...; pop esi; mov esp, ebp; pop ebp; ret
      {0x467a72, {0xd9, 0x86, 0x28, 0x01, 0x00, 0x00, 0xdc, 0x05}, 8, 0x519f88, 12,
       {0xc6, 0x86, 0x0c, 0x01, 0x00, 0x00, 0x01, 0x5e, 0x8b, 0xe5, 0x5d, 0xc3}, -1, 0, "ox"},
      // bugger 0x43daea: fld [edi+128]; fld qword [k]; fadd st1, st0 -> ...; pop edi; pop esi; mov esp, ebp; pop ebp; ret
      {0x43daea, {0xd9, 0x87, 0x28, 0x01, 0x00, 0x00, 0xdd, 0x05, 0, 0, 0, 0, 0xdc, 0xc1}, 8, 0x519b70, 14,
       {0xc6, 0x87, 0x0c, 0x01, 0x00, 0x00, 0x01, 0x5f, 0x5e, 0x8b, 0xe5, 0x5d, 0xc3, 0xcc}, -1, 0, "bugger"},
      // flower 0x42c877 (vtable 0x513424; owner: "a ghost image floating up the web"): its death (0x42d010) spawns a
      // "flash" (kept) and state 0x6f grows the explode sizes 10.2 t / 15.3 t for 500 frames. fld [edi+128]; fadd [k];
      // fstp [esp+38] -> ...; pop edi; pop esi; pop ebx; mov esp, ebp; pop ebp; ret
      {0x42c877, {0xd9, 0x87, 0x28, 0x01, 0x00, 0x00, 0xdc, 0x05, 0, 0, 0, 0, 0xd9, 0x5c, 0x24, 0x38}, 8, 0x519f88, 16,
       {0xc6, 0x87, 0x0c, 0x01, 0x00, 0x00, 0x01, 0x5f, 0x5e, 0x5b, 0x8b, 0xe5, 0x5d, 0xc3, 0xcc, 0xcc}, -1, 0,
       "flower"},
      // beamer 0x40a750 (the UFO-like one from level 81; vtable 0x513574, update 0x40a710): state 0x6f writes the
      // explode sizes from the fldz still on the FPU stack (0x40a724) = 0, a still body drifting 100 frames. fld
      // [esi+128]; fadd [k]; fstp [esp+4] -> ...; fstp st0 (that fldz); pop esi; mov esp, ebp; pop ebp; ret
      {0x40a750, {0xd9, 0x86, 0x28, 0x01, 0x00, 0x00, 0xdc, 0x05, 0, 0, 0, 0, 0xd9, 0x5c, 0x24, 0x04}, 8, 0x519b70, 16,
       {0xc6, 0x86, 0x0c, 0x01, 0x00, 0x00, 0x01, 0xdd, 0xd8, 0x5e, 0x8b, 0xe5, 0x5d, 0xc3, 0xcc, 0xcc}, -1, 0,
       "beamer"},
      // boulder 0x46ce83 (the one that splits, "C" in the level scripts; vtable 0x5133a4, update 0x46ce20): state 0x6f
      // (its death 0x46d050 splits it, 0x46d4b0) flies on 100 frames fading, explode sizes 0.007 t / 0.005 t. fld
      // [esi+128]; mov eax, [esi]; fadd [k] -> mov byte [esi+10c], 1; jmp 0x46cf07 (its own end: call 0x426b90 ...)
      {0x46ce83, {0xd9, 0x86, 0x28, 0x01, 0x00, 0x00, 0x8b, 0x06, 0xdc, 0x05}, 10, 0x519b70, 14,
       {0xc6, 0x86, 0x0c, 0x01, 0x00, 0x00, 0x01, 0, 0, 0, 0, 0, 0xcc, 0xcc}, 7, 0x46cf07, "boulder"},
  };
  static bool told = false;
  static bool last = false;
  const bool pop = settings::Num("ox_death_pop", 1) != 0;
  if (told && pop == last) return;
  told = true;
  last = pop;
  for (const DeathPatch& d : kPatches) PatchDeath(d, pop);
}

void PatchLevelSelect() {
  static const BYTE kDemo[10] = {0xc7, 0x86, 0x8c, 0x73, 0x00, 0x00, 0x11, 0x00, 0x00, 0x00};   // mov [esi+738c], 11h
  static const BYTE kFix[10] = {0xff, 0x8e, 0x8c, 0x73, 0x00, 0x00, 0x90, 0x90, 0x90, 0x90};    // dec [esi+738c]
  static const BYTE kAll[10] = {0xc7, 0x86, 0x8c, 0x73, 0x00, 0x00, 0x63, 0x00, 0x00, 0x00};    // mov [esi+738c], 63h
  static const bool test_all = std::getenv("TXKPC_TEST_ALL_LEVELS") != nullptr;   // (tests: the demo's 17 levels)
  if (test_all) return;
  g_unlock_all = settings::Num("txkpc_unlock_levels", 0) != 0;
  static bool hooked = false;
  if (!hooked) {
    hooked = true;
    static const BYTE kStart[7] = {0x8b, 0x84, 0x86, 0x30, 0x75, 0x00, 0x00};
    static const BYTE kShow[7] = {0x8b, 0x8c, 0x86, 0x30, 0x75, 0x00, 0x00};
    const bool a = CallPatch7(0x4314cc, kStart, reinterpret_cast<void*>(&UnlockLivesEax), "unlock: start lives");
    const bool b = CallPatch7(0x43678e, kShow, reinterpret_cast<void*>(&UnlockLivesEcx), "unlock: shown lives");
    Log("level select: unreached levels' lives hooked (%d / %d)\n", int(a), int(b));
  }
  BYTE* at = reinterpret_cast<BYTE*>(GameAddr(0x438621));
  const BYTE* want = g_unlock_all ? kAll : kFix;
  if (std::memcmp(at, want, 10) == 0) return;
  if (std::memcmp(at, kDemo, 10) != 0 && std::memcmp(at, g_unlock_all ? kFix : kAll, 10) != 0) {   // not ours / the demo's
    static bool told = false;
    if (!told) Log("level select: unexpected bytes at 00438621: left alone\n");
    told = true;
    return;
  }
  DWORD old;
  if (!VirtualProtect(at, 10, PAGE_EXECUTE_READWRITE, &old)) return;
  std::memcpy(at, want, 10);
  VirtualProtect(at, 10, old, &old);
  FlushInstructionCache(GetCurrentProcess(), at, 10);
  Log("level select: %s\n", g_unlock_all ? "all 100 levels (cheat)" : "only levels reached (the demo's 17 taken out, limit - 1)");
}

// ---- bonus round failure message (2026-12-07; a player: rings say "YOU STRAYED FROM THE GREEN PATH", the path says
// "YOU MISSED A RING"). The bonus object ([game+0x70c8], vtable 0x50ce84, init 0x40be60) picks its kind from a bonus
// counter: kind = [game+0x6f50] & 1, kept at bonus+0xc (0 rings, 1 green path; the demo alternates). The failure
// message at 0x4361ba still tests the level's bit 4 ([game+0x6f70] & 0x10), as the PS Vita - which picks the kind from
// that bit too (eboot 0x81036d56; ubfx level #4 into its bonus object). So the test is pointed at the kind: the 7-byte
// test becomes a call to BonusKindTest + 2 NOPs; flags survive to the jne at 0x436208 (only x87 loads / stores, movs).
__declspec(naked) void BonusKindTest() {
  __asm {
    push eax
    mov eax, dword ptr [ebx + 0x70c8]
    test byte ptr [eax + 0x0c], 1
    pop eax
    ret
  }
}
void PatchBonusMessage() {
  static const BYTE kDemo[7] = {0xf6, 0x83, 0x70, 0x6f, 0x00, 0x00, 0x10};   // test byte ptr [ebx+6f70h], 10h
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  BYTE* at = base + (0x4361ba - 0x400000);
  BYTE fix[7] = {0xe8, 0, 0, 0, 0, 0x90, 0x90};
  const int32_t rel = int32_t(reinterpret_cast<BYTE*>(&BonusKindTest) - (at + 5));
  std::memcpy(fix + 1, &rel, 4);
  if (std::memcmp(at, fix, 7) == 0) return;
  if (std::memcmp(at, kDemo, 7) != 0) {
    static bool told = false;
    if (!told) Log("bonus message: unexpected bytes at 004361ba: left alone\n");
    told = true;
    return;
  }
  DWORD old;
  if (!VirtualProtect(at, 7, PAGE_EXECUTE_READWRITE, &old)) return;
  std::memcpy(at, fix, 7);
  VirtualProtect(at, 7, old, &old);
  FlushInstructionCache(GetCurrentProcess(), at, 7);
  Log("bonus message: follows the round's kind\n");
}

// Rings round, stick up / down (2026-12-07; a player: "the stick is supposed to be inverted vertically on the rings").
// The bonus update (0x40e270, vtable 0x50ce84 slot 0) copies the game's stick (+0x108 x, +0x10c y) into locals; only
// the rings use y (the green path overwrites it, 0x40e3ce). The PS Vita's stick y grows downward and its game reads it
// as is - the same cause as the warp's inverted feel. With "Steering in warps and rings: PS Vita" the load of y
// (fld dword ptr [ecx+10Ch], 6 bytes at 0x40e292) becomes a call to RingsStickY (+ a NOP): load, negate, return - no
// flags touched (the je at 0x40e29e tests the kind's sub before it).
__declspec(naked) void RingsStickY() {
  __asm {
    fld dword ptr [ecx + 0x10c]
    fchs
    ret
  }
}
void PatchRingsStickY() {
  static const BYTE kDemo[6] = {0xd9, 0x81, 0x0c, 0x01, 0x00, 0x00};   // fld dword ptr [ecx+10Ch]
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  BYTE* at = base + (0x40e292 - 0x400000);
  BYTE fix[6] = {0xe8, 0, 0, 0, 0, 0x90};
  const int32_t rel = int32_t(reinterpret_cast<BYTE*>(&RingsStickY) - (at + 5));
  std::memcpy(fix + 1, &rel, 4);
  const BYTE* want = g_warp_vita ? fix : kDemo;
  if (std::memcmp(at, want, 6) == 0) return;
  if (std::memcmp(at, kDemo, 6) != 0 && std::memcmp(at, fix, 6) != 0) {
    static bool told = false;
    if (!told) Log("rings stick: unexpected bytes at 0040e292: left alone\n");
    told = true;
    return;
  }
  DWORD old;
  if (!VirtualProtect(at, 6, PAGE_EXECUTE_READWRITE, &old)) return;
  std::memcpy(at, want, 6);
  VirtualProtect(at, 6, old, &old);
  FlushInstructionCache(GetCurrentProcess(), at, 6);
  Log("rings stick: up / down %s\n", g_warp_vita ? "as the PS Vita (inverted)" : "as the demo");
}

// ---- rings steering as the PS Vita's (2026-12-07; owner: "compare the Vita / PC rings round"). Both updates are the
// same code (Vita 0x81018e4a, fields 8 bytes lower; PC 0x40e3f7) reading the same stick (Vita G+0xe0 / 0xe4 = PC
// G+0x108 / 0x10c), rotated by the round's spin, then per game frame: velocity += stick x accel, clamped; x 0.9 per
// frame while that stick axis is exactly 0. The numbers differ:
//   PC demo: per layout (8; table 0x50c590, 96 bytes each: +0x4c x 10 = x top, / 20 = x accel; +0x5c x x top = y top,
//            / 20 = y accel) -> layout 0: x accel 0.002, top 0.04; y accel 0.006, top 0.12 (layouts 3-7 slower); 0.9.
//   PS Vita: fixed in the code for every layout: x accel 0.005, top 0.2; y accel 0.01, top 0.03; 0.95 (0x81018f40 ..
//            0x8101912c). So: sideways 2.5x the push and 5x the top speed, up / down a quarter of the top speed,
//            more coasting. The rest (0.97 / 0.0001 / 0.3 / 0.4 terms, the +-4 height stops) is alike.
// With "Steering: PS Vita" (warp_steer 1 / 2) RingsVita writes the Vita's four into the round (bonus +0xa48 x top,
// +0xa4c x accel, +0xa50 y top, +0xa54 y accel: used only by the update; the layout's own are kept and put back for
// "Original"), and the update's damping load (fld qword [0x519cf0] at 0x40e49f, a 0.9 shared by ~20 other places) reads
// g_rings_damp instead. Not compared: the Vita's ring layouts (its table 0x81070e10.. has another record format).
// SPIN RINGS: both games have the same 8 ring types (PC bonusRing vtable 0x50ce9c, handler 0x412fb9 switch on ring
// +0x168; Vita 0x8101b148 on +0x140): 1 speed x1.1, 3 flag + timer, 5 / 6 spin speed (bonus +0x14) up / down, 7 / 8
// sideways kick +-0.1 (+0xf4), else a plain ring. The spin step differs: PC 0.0004 ([0x51a908]), Vita 0.002 (5x) - on
// the PC the course hardly turns. With PS Vita steering the fadd / fsub at 0x4130bb / 0x4130cf read g_ring_spin.
double g_rings_damp = 0.9;
double g_ring_spin = 0.0004;
// A 6-byte x87 "op qword ptr [abs]" at `at` (exe address; opcode bytes op0 op1, as made reading `demo`) pointed at `to`.
bool RedirectFpuOperand(uintptr_t at, BYTE op0, BYTE op1, uint32_t demo, const double* to, const char* what) {
  BYTE* p = reinterpret_cast<BYTE*>(GameAddr(at));
  BYTE want[6] = {op0, op1, 0, 0, 0, 0}, made[6] = {op0, op1, 0, 0, 0, 0};
  const uint32_t addr = uint32_t(reinterpret_cast<uintptr_t>(to)), loaded = GameOperand(demo);
  std::memcpy(want + 2, &addr, 4);
  std::memcpy(made + 2, &loaded, 4);
  if (std::memcmp(p, want, 6) == 0) return true;
  if (std::memcmp(p, made, 6) != 0) {
    Log("%s: unexpected bytes at %08x: left alone\n", what, unsigned(at));
    return false;
  }
  DWORD old;
  if (!VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old)) return false;
  std::memcpy(p, want, 6);
  VirtualProtect(p, 6, old, &old);
  FlushInstructionCache(GetCurrentProcess(), p, 6);
  return true;
}
void RingsVita() {
  BYTE kDemo[6] = {0xdd, 0x05, 0, 0, 0, 0};   // fld qword ptr [0x519cf0], as loaded
  const uint32_t demo_operand = GameOperand(0x519cf0);
  std::memcpy(kDemo + 2, &demo_operand, 4);
  BYTE* at = reinterpret_cast<BYTE*>(GameAddr(0x40e49f));
  BYTE fix[6] = {0xdd, 0x05, 0, 0, 0, 0};
  const uint32_t addr = uint32_t(reinterpret_cast<uintptr_t>(&g_rings_damp));
  std::memcpy(fix + 2, &addr, 4);
  if (std::memcmp(at, fix, 6) != 0) {
    if (std::memcmp(at, kDemo, 6) != 0) {
      static bool told = false;
      if (!told) Log("rings: unexpected bytes at 0040e49f: left alone\n");
      told = true;
      return;
    }
    DWORD old;
    if (!VirtualProtect(at, 6, PAGE_EXECUTE_READWRITE, &old)) return;
    std::memcpy(at, fix, 6);
    VirtualProtect(at, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 6);
    Log("rings: damping read from the helper\n");
  }
  g_rings_damp = g_warp_vita ? 0.95 : 0.9;
  g_ring_spin = g_warp_vita ? 0.002 : 0.0004;
  static bool spin_tried = false;   // (once: the patch stays)
  if (!spin_tried) {
    spin_tried = true;
    if (RedirectFpuOperand(0x4130bb, 0xdc, 0x05, 0x51a908, &g_ring_spin, "ring spin") &&
        RedirectFpuOperand(0x4130cf, 0xdc, 0x25, 0x51a908, &g_ring_spin, "ring spin"))
      Log("rings: spin step read from the helper\n");
  }
  static BYTE* seen = nullptr;   // the round whose own numbers are kept
  static float own[4] = {0, 0, 0, 0};
  __try {
    BYTE* g = GameObj();
    BYTE* b = g ? *reinterpret_cast<BYTE**>(g + 0x70c8) : nullptr;
    if (!b || *reinterpret_cast<int*>(b + 0xc) != 0) { seen = nullptr; return; }
    auto* f = reinterpret_cast<float*>(b + 0xa48);   // x top, x accel, y top, y accel
    static const float kVita[4] = {0.2f, 0.005f, 0.03f, 0.01f};
    if (b != seen) {   // (the layout's own, made as the init 0x40c13a.. does: not read back, a state may hold ours)
      seen = b;
      const int layout = *reinterpret_cast<int*>(b + 0xa3c);
      if (layout < 0 || layout > 7) { seen = nullptr; return; }
      const BYTE* rec = reinterpret_cast<const BYTE*>(GameAddr(0x50c590) + 96 * layout);
      own[0] = float(*reinterpret_cast<const float*>(rec + 0x4c) * 10.0);
      own[1] = float(own[0] / 20.0);
      own[2] = *reinterpret_cast<const float*>(rec + 0x5c) * own[0];
      own[3] = float(own[2] / 20.0);
      Log("rings: layout's steering x %.4f / %.4f, y %.4f / %.4f -> %s\n", own[1], own[0], own[3], own[2],
          g_warp_vita ? "PS Vita's" : "kept");
      // Forward speed (bonus +0x80, negative = forward; the speed-up rings x1.1 it): the PC's is the layout's
      // (table +0x48: 0.01 .. 0.06), the Vita's init stores -0.14 for every layout (0x8101a54e). Set once per round.
      static const char* test_speed = std::getenv("TXKPC_RINGS_SPEED");
      double& vz = *reinterpret_cast<double*>(b + 0x80);
      if (g_warp_vita && vz < 0 && vz > -0.1) {
        const double was = vz;
        vz = test_speed ? -std::atof(test_speed) : -0.14;
        Log("rings: forward speed %.3f -> %.3f\n", -was, -vz);
      }
    }
    std::memcpy(f, g_warp_vita ? kVita : own, sizeof(own));
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    seen = nullptr;
  }
}

// The test menu's bonus round: the game starts one when [game+0x6f84] is set (checked each frame at 0x431edf, cleared
// by the starter 0x435730); its kind is the bonus counter's lowest bit ([game+0x6f50]; 0 rings, 1 green path; the
// init 0x40be60 counts it on). Started mid-level the level's enemies / labels may linger; the round ends as usual.
void StartBonusRequest() {
  if (g_bonus_request < 0) return;
  const int kind = g_bonus_request;
  g_bonus_request = -1;
  BYTE* g = GameObj();
  if (!g || !InPlayNow()) return;
  int& counter = *reinterpret_cast<int*>(g + 0x6f50);
  counter = (counter & ~1) | kind;
  g[0x6f84] = 1;
  Log("test menu: bonus round %s started\n", kind ? "green path" : "rings");
}

// ---- the player's name on the high-score boards ----
// The demo has no name entry: like the PS Vita game (NOTES.md "TxK player name on the high scores") a new score row
// takes the name in its score object - the object at [0x593784] (made at 0x404730), name at +0x28 (20 bytes), set to
// "last-logged" at start-up (0x409a93) and never changed - copied by the insert at 0x409640 (called at 0x409d42).
// The loaded save (debug_savedata.dat, as in the file) is at [0x593830] + 0x89c: "TXKDATA", then three boards of
// 0x134 at + 0x8a4: "SCOREL0", the name (20), 10 rows of 0x1c {score, rank, name (20)}; the byte at + 0x1130 is 1
// while it is being read / written (0x409e6a waits on it). The score object's copy shown on the boards: names at +0x8c,
// 10 x 0x11 (0x409920). Each Present, with a name set (player_name): the name written into the score object (new
// scores take it at once), and rows named "last-logged" or the previous name (high_score_name) renamed - in memory;
// the game writes them to the save with its next score.
std::string g_names_applied;   // (the name last written; logged once per change)
void ApplyPlayerName() {
  const std::string name = settings::Str("player_name", "").substr(0, 16);
  if (name.empty()) return;
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  if (std::memcmp(base + (0x50cbe8 - 0x400000), "last-logged", 12) != 0) {   // not the demo's exe: leave it
    static bool told = false;
    if (!told) Log("player name: not the demo's exe, left alone\n");
    told = true;
    return;
  }
  const std::string old_name = settings::Str("high_score_name", "");
  auto put = [&](char* at, size_t size) {
    char b[20] = {};
    std::memcpy(b, name.data(), std::min(name.size(), size - 1));
    if (std::memcmp(at, b, size) != 0) std::memcpy(at, b, size);
  };
  auto is_old = [&](const char* at, size_t size) {
    const std::string s(at, strnlen(at, size));
    return s != name && (s == "last-logged" || (!old_name.empty() && s == old_name));
  };
  int renamed = 0;
  bool boards = false;   // (the save was there: high_score_name may move on)
  if (BYTE* obj = *reinterpret_cast<BYTE**>(base + (0x593784 - 0x400000))) {
    put(reinterpret_cast<char*>(obj + 0x28), 20);
    for (int r = 0; r < 10; ++r) {
      char* n = reinterpret_cast<char*>(obj + 0x8c + r * 0x11);
      if (is_old(n, 0x11)) { put(n, 0x11); ++renamed; }
    }
  }
  if (BYTE* save = *reinterpret_cast<BYTE**>(base + (0x593830 - 0x400000)); save && save[0x1130] != 1) {
    for (int b = 0; b < 3; ++b) {
      BYTE* board = save + 0x8a4 + b * 0x134;
      if (std::memcmp(board, "SCOREL0", 8) != 0) continue;
      boards = true;
      if (is_old(reinterpret_cast<char*>(board + 8), 20)) put(reinterpret_cast<char*>(board + 8), 20);
      for (int r = 0; r < 10; ++r) {
        char* n = reinterpret_cast<char*>(board + 0x1c + r * 0x1c + 8);
        if (is_old(n, 20)) { put(n, 20); ++renamed; }
      }
    }
  }
  if (renamed) Log("player name: %d rows renamed to \"%s\"\n", renamed, name.c_str());
  if (boards && name != g_names_applied) {
    Log("player name: \"%s\" (boards had \"%s\")\n", name.c_str(), old_name.c_str());
    g_names_applied = name;
    if (name != old_name) settings::Save("high_score_name", name);
  }
}

// ---- tests: another desktop size ----
int g_test_w = 0, g_test_h = 0;
using DesktopRectFn = BOOL(WINAPI*)(HWND, RECT*);
DesktopRectFn g_real_desktop_rect = nullptr;
BOOL WINAPI HookDesktopRect(HWND desktop, RECT* r) {
  const BOOL ok = g_real_desktop_rect(desktop, r);
  if (ok && r) *r = {0, 0, g_test_w, g_test_h};
  return ok;
}

// ---- sound: FMOD's master volume ----
void* g_fmod_system = nullptr;
using SysCreateFn = int(WINAPI*)(void**);
SysCreateFn g_real_sys_create = nullptr;
int WINAPI HookSysCreate(void** sys) {
  const int r = g_real_sys_create(sys);
  if (r == 0 && sys) { g_fmod_system = *sys; arena::Record(200, *sys); }
  Log("FMOD_System_Create: %d\n", r);
  // TXKPC_WAV=1 (tests: its loudness for volume.cpp): FMOD's own WAV writer instead of the sound card, in real time
  // (FMOD_OUTPUTTYPE_WAVWRITER = 3 in this FMOD); it writes fmodoutput.wav in the game's folder.
  if (r == 0 && std::getenv("TXKPC_WAV")) {
    auto set_output = reinterpret_cast<int(WINAPI*)(void*, int)>(
        GetProcAddress(GetModuleHandleW(L"fmod.dll"), "FMOD_System_SetOutput"));
    Log("FMOD output: WAV writer: %d\n", set_output ? set_output(*sys, 3) : -1);
  }
  return r;
}
float g_applied_gain = -1.f;
void ApplyMusicMute();
void ApplyGain() {
  ApplyMusicMute();
  if (!g_fmod_system) return;
  const float gain = volume::Gain();
  if (gain == g_applied_gain) return;
  HMODULE fmod = GetModuleHandleW(L"fmod.dll");
  auto get_master = reinterpret_cast<int(WINAPI*)(void*, void**)>(GetProcAddress(fmod, "FMOD_System_GetMasterChannelGroup"));
  auto set_volume = reinterpret_cast<int(WINAPI*)(void*, float)>(GetProcAddress(fmod, "FMOD_ChannelGroup_SetVolume"));
  void* group = nullptr;
  if (get_master && set_volume && get_master(g_fmod_system, &group) == 0 && group) {
    const int r = set_volume(group, gain);
    Log("master volume %.3f: %d\n", gain, r);
    g_applied_gain = gain;
  }
}

// ---- the game's SFX volume (a demo bug: its slider did nothing) ----
// The game's Volume screen (Options > MUSIC/FX VOLUME) stores the FX level (0 .. 2) in 0x57627c and saves it, but nothing
// reads it: both effect players (0x476da0 / 0x476e70, call sites 0x476e37 / 0x476f22) give FMOD's setVolume only the
// effect's own volume; the music channel reads its level (0x576278) at every setVolume. Same bytes in TxK-DK2,
// TxK-Desktop(.fixed) and TxK-Stereo-Capture. Those two calls go through SfxSetVolume, which scales by the FX level.
// (Relative to the exe's base: with save states off the game may not be at 0x400000.)
using ChSetVolumeFn = int(WINAPI*)(void*, float);
ChSetVolumeFn* g_sfx_iat = nullptr;   // the game's setVolume import slot (read at each call: arena.h may hook it)
const float* g_sfx_level = nullptr;
int WINAPI SfxSetVolume(void* ch, float v) {
  float level = *g_sfx_level;
  if (!(level >= 0.f)) level = 0.f;   // (NaN too)
  if (level > 2.f) level = 2.f;   // (the faders go 0 .. 200%, 20% a step; music too)
  static unsigned calls = 0;
  static float logged = -1.f;
  if (++calls <= 3 || level != logged) Log("SFX volume: call %u: %.2f x FX level %.2f\n", calls, v, level);
  logged = level;
  return (*g_sfx_iat)(ch, v * level);
}
void* g_sfx_set_volume = reinterpret_cast<void*>(&SfxSetVolume);   // what the patched calls read

// ---- the music off while the launcher's jukebox plays (menu "Jukebox plays during gameplay", jukebox_in_game) ----
// The music channel's four setVolume calls (each with its level, 0x576278): 0x4014d5, 0x477272, 0x480b27, 0x480bc3 -
// the same bytes in TxK-DK2 and TxK-Desktop - go through MusicSetVolume, which gives FMOD 0 while it is set. The
// channel it last set is set again when the setting changes (ApplyMusicMute, with ApplyGain each frame).
void* g_music_ch = nullptr;
float g_music_v = 1.f;
int g_music_muted = -1;   // as FMOD last heard it (-1 = no music call yet)
bool MusicMuted() { return settings::Num("jukebox_in_game", 0) != 0; }
int WINAPI MusicSetVolume(void* ch, float v) {
  g_music_ch = ch;
  g_music_v = v;
  g_music_muted = MusicMuted() ? 1 : 0;
  return (*g_sfx_iat)(ch, g_music_muted ? 0.f : v);
}
void* g_music_set_volume = reinterpret_cast<void*>(&MusicSetVolume);
// Save states (arena.h): the volume the game gave the channel, not the 0 FMOD has while it is silenced; and a load's new
// channel set as the game would.
bool MusicGameVolume(void* ch, float* v) {
  if (ch != g_music_ch || g_music_muted < 0) return false;
  *v = g_music_v;
  return true;
}
int MusicApplyVolume(void* ch, float v) { return MusicSetVolume(ch, v); }
void ApplyMusicMute() {
  const int muted = MusicMuted() ? 1 : 0;
  if (!g_sfx_iat || !g_music_ch || g_music_muted < 0 || muted == g_music_muted) return;
  g_music_muted = muted;
  const int r = (*g_sfx_iat)(g_music_ch, muted ? 0.f : g_music_v);   // (a stopped channel: FMOD refuses the handle)
  Log("music %s for the jukebox: %d\n", muted ? "off" : "back on", r);
}
void PatchMusicVolume() {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  const uintptr_t rebase = uintptr_t(base) - 0x400000;
  const uint32_t demo = uint32_t(0x4d23c0 + rebase), ours = uint32_t(reinterpret_cast<uintptr_t>(&g_music_set_volume));
  int patched = 0;
  for (uintptr_t at : {0x4014d5u, 0x477272u, 0x480b27u, 0x480bc3u}) {
    BYTE* p = base + (at - 0x400000);
    BYTE made[6] = {0xff, 0x15, 0, 0, 0, 0}, want[6] = {0xff, 0x15, 0, 0, 0, 0};
    std::memcpy(made + 2, &demo, 4);
    std::memcpy(want + 2, &ours, 4);
    if (std::memcmp(p, made, 6) != 0) {
      Log("music volume: unexpected bytes at %08x: left alone\n", unsigned(at));
      continue;
    }
    DWORD old;
    if (!VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old)) continue;
    std::memcpy(p, want, 6);
    VirtualProtect(p, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 6);
    ++patched;
  }
  Log("music volume: %d of 4 music calls can be silenced for the jukebox\n", patched);
  arena::g_music_game_volume = &MusicGameVolume;
  arena::g_music_apply_volume = &MusicApplyVolume;
}
void PatchSfxVolume() {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  const uintptr_t rebase = uintptr_t(base) - 0x400000;
  g_sfx_iat = reinterpret_cast<ChSetVolumeFn*>(0x4d23c0 + rebase);
  g_sfx_level = reinterpret_cast<const float*>(0x57627c + rebase);
  const uint32_t demo = uint32_t(0x4d23c0 + rebase), ours = uint32_t(reinterpret_cast<uintptr_t>(&g_sfx_set_volume));
  int patched = 0;
  for (uintptr_t at : {0x476e37u, 0x476f22u}) {
    BYTE* p = base + (at - 0x400000);
    BYTE made[6] = {0xff, 0x15, 0, 0, 0, 0}, want[6] = {0xff, 0x15, 0, 0, 0, 0};
    std::memcpy(made + 2, &demo, 4);
    std::memcpy(want + 2, &ours, 4);
    if (std::memcmp(p, made, 6) != 0) {
      Log("SFX volume: unexpected bytes at %08x: left alone\n", unsigned(at));
      continue;
    }
    DWORD old;
    if (!VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old)) continue;
    std::memcpy(p, want, 6);
    VirtualProtect(p, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 6);
    ++patched;
  }
  Log("SFX volume: %d of 2 effect calls follow the FX slider\n", patched);
  PatchMusicVolume();
}

// ---- the menu over the game: D3D11 ----
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
PresentFn g_real_present = nullptr;

struct Overlay {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext1* ctx = nullptr;
  ID3DDeviceContextState* state = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11SamplerState* sampler = nullptr;
  ID3D11BlendState* blend = nullptr;
  ID3D11Texture2D* frozen = nullptr;   // the game's last picture
  ID3D11ShaderResourceView* frozen_srv = nullptr;
  ID3D11Texture2D* menu_tex = nullptr; // the menu, drawn by SDL into `surface`
  ID3D11ShaderResourceView* menu_srv = nullptr;
  int bw = 0, bh = 0, mw = 0, mh = 0;
  SDL_Surface* surface = nullptr;
  SDL_Renderer* ren = nullptr;
  bool ok = false;
} g_ov;

template <class T> void Release(T*& p) { if (p) { p->Release(); p = nullptr; } }

void FreeSized() {
  Release(g_ov.frozen_srv);
  Release(g_ov.frozen);
  Release(g_ov.menu_srv);
  Release(g_ov.menu_tex);
  if (g_ov.ren) SDL_DestroyRenderer(g_ov.ren);
  if (g_ov.surface) SDL_DestroySurface(g_ov.surface);
  g_ov.ren = nullptr;
  g_ov.surface = nullptr;
  g_ov.bw = g_ov.bh = 0;
}

// The overlay's context state, shaders, sampler and blend on g_ov.dev (once); false: can't draw (logged).
bool InitOverlayDevice() {
  if (g_ov.ctx) return g_ov.ok;
  {
    ID3D11DeviceContext* c = nullptr;
    g_ov.dev->GetImmediateContext(&c);
    c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g_ov.ctx));
    c->Release();
    ID3D11Device1* d1 = nullptr;
    g_ov.dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&d1));
    if (!g_ov.ctx || !d1) { Log("overlay: no D3D11.1\n"); Release(d1); return false; }
    const D3D_FEATURE_LEVEL fl = g_ov.dev->GetFeatureLevel();
    const UINT flags = (g_ov.dev->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
                           ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
    HRESULT hr = d1->CreateDeviceContextState(flags, &fl, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr,
                                              &g_ov.state);
    d1->Release();
    if (FAILED(hr)) { Log("overlay: context state %08lx\n", hr); return false; }
    g_ov.dev->CreateVertexShader(kOverlayVS, sizeof(kOverlayVS), nullptr, &g_ov.vs);
    g_ov.dev->CreatePixelShader(kOverlayPS, sizeof(kOverlayPS), nullptr, &g_ov.ps);
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    g_ov.dev->CreateSamplerState(&sd, &g_ov.sampler);
    D3D11_BLEND_DESC bl{};
    bl.RenderTarget[0].BlendEnable = TRUE;   // premultiplied (see Draw: SDL's blending into a clear surface)
    bl.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    g_ov.dev->CreateBlendState(&bl, &g_ov.blend);
    g_ov.ok = g_ov.vs && g_ov.ps && g_ov.sampler && g_ov.blend;
  }
  return g_ov.ok;
}

// Ready for this swap chain's back buffer; false: can't draw (logged).
bool PrepareOverlay(IDXGISwapChain* sc, ID3D11Texture2D* bb) {
  D3D11_TEXTURE2D_DESC bd;
  bb->GetDesc(&bd);
  if (!g_ov.ctx) {   // (not g_ov.dev: a test screenshot before the first menu sets that one alone)
    if (const HRESULT hr = g_ov.dev ? S_OK : sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_ov.dev));
        FAILED(hr)) {
      Log("overlay: GetDevice %08lx\n", hr);
      return false;
    }
    InitOverlayDevice();
    Log("overlay: device ready (%s), back buffer %ux%u format %d samples %u\n", g_ov.ok ? "ok" : "FAILED", bd.Width,
        bd.Height, int(bd.Format), bd.SampleDesc.Count);
  }
  if (!g_ov.ok) return false;
  if (int(bd.Width) != g_ov.bw || int(bd.Height) != g_ov.bh) {
    FreeSized();
    D3D11_TEXTURE2D_DESC fd = bd;
    fd.SampleDesc = {1, 0};
    fd.Usage = D3D11_USAGE_DEFAULT;
    fd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    fd.CPUAccessFlags = 0;
    fd.MiscFlags = 0;
    fd.MipLevels = fd.ArraySize = 1;
    if (FAILED(g_ov.dev->CreateTexture2D(&fd, nullptr, &g_ov.frozen)) ||
        FAILED(g_ov.dev->CreateShaderResourceView(g_ov.frozen, nullptr, &g_ov.frozen_srv))) {
      Log("overlay: frozen texture failed\n");
      return false;
    }
    // The menu at about 1080 lines (4K: half size, scaled up smoothly): the software renderer's work stays small.
    const int k = std::max(1, int(std::lround(bd.Height / 1080.0)));
    g_ov.mw = int(bd.Width) / k;
    g_ov.mh = int(bd.Height) / k;
    D3D11_TEXTURE2D_DESC md{};
    md.Width = UINT(g_ov.mw);
    md.Height = UINT(g_ov.mh);
    md.MipLevels = md.ArraySize = 1;
    md.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    md.SampleDesc = {1, 0};
    md.Usage = D3D11_USAGE_DYNAMIC;
    md.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    md.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(g_ov.dev->CreateTexture2D(&md, nullptr, &g_ov.menu_tex)) ||
        FAILED(g_ov.dev->CreateShaderResourceView(g_ov.menu_tex, nullptr, &g_ov.menu_srv))) {
      Log("overlay: menu texture failed\n");
      return false;
    }
    g_ov.surface = SDL_CreateSurface(g_ov.mw, g_ov.mh, SDL_PIXELFORMAT_RGBA32);
    g_ov.ren = g_ov.surface ? SDL_CreateSoftwareRenderer(g_ov.surface) : nullptr;
    if (!g_ov.ren) {
      Log("overlay: software renderer: %s\n", SDL_GetError());
      return false;
    }
    g_ov.bw = int(bd.Width);
    g_ov.bh = int(bd.Height);
    Log("overlay: %dx%d, menu drawn at %dx%d\n", g_ov.bw, g_ov.bh, g_ov.mw, g_ov.mh);
  }
  return true;
}

void Freeze(ID3D11Texture2D* bb) {
  D3D11_TEXTURE2D_DESC bd;
  bb->GetDesc(&bd);
  if (bd.SampleDesc.Count > 1) g_ov.ctx->ResolveSubresource(g_ov.frozen, 0, bb, 0, bd.Format);
  else g_ov.ctx->CopyResource(g_ov.frozen, bb);
}

// The menu, by SDL's software renderer into a clear surface. Its blending (rgb = src * a + dst * (1 - a),
// a = a + dst_a * (1 - a)) leaves premultiplied colour, and ADD blending adds colour without coverage: drawn over the
// game with ONE, INV_SRC_ALPHA both come out as they would on the screen.
void UploadMenu() {
  SDL_SetRenderDrawBlendMode(g_ov.ren, SDL_BLENDMODE_NONE);
  SDL_SetRenderDrawColor(g_ov.ren, 0, 0, 0, 0);
  SDL_RenderClear(g_ov.ren);
  menu::Draw(g_ov.ren, g_ov.mw, g_ov.mh);
  menu::DrawToast(g_ov.ren, g_ov.mw, g_ov.mh, SDL_GetTicksNS());
  SDL_RenderPresent(g_ov.ren);
  D3D11_MAPPED_SUBRESOURCE m;
  if (SUCCEEDED(g_ov.ctx->Map(g_ov.menu_tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
    for (int y = 0; y < g_ov.mh; ++y)
      std::memcpy(static_cast<BYTE*>(m.pData) + size_t(y) * m.RowPitch,
                  static_cast<BYTE*>(g_ov.surface->pixels) + size_t(y) * g_ov.surface->pitch, size_t(g_ov.mw) * 4);
    g_ov.ctx->Unmap(g_ov.menu_tex, 0);
  }
}

// The frozen picture and the menu over it, into the back buffer.
void DrawOverlay(ID3D11Texture2D* bb) {
  UploadMenu();
  ID3D11RenderTargetView* rtv = nullptr;
  D3D11_TEXTURE2D_DESC bd;
  bb->GetDesc(&bd);
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  rd.Format = bd.Format;
  rd.ViewDimension = bd.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
  if (FAILED(g_ov.dev->CreateRenderTargetView(bb, &rd, &rtv))) return;
  ID3DDeviceContextState* prev = nullptr;
  g_ov.ctx->SwapDeviceContextState(g_ov.state, &prev);
  D3D11_VIEWPORT vp{0, 0, float(bd.Width), float(bd.Height), 0, 1};
  g_ov.ctx->RSSetViewports(1, &vp);
  g_ov.ctx->OMSetRenderTargets(1, &rtv, nullptr);
  g_ov.ctx->IASetInputLayout(nullptr);
  g_ov.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  g_ov.ctx->VSSetShader(g_ov.vs, nullptr, 0);
  g_ov.ctx->PSSetShader(g_ov.ps, nullptr, 0);
  g_ov.ctx->PSSetSamplers(0, 1, &g_ov.sampler);
  g_ov.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
  g_ov.ctx->PSSetShaderResources(0, 1, &g_ov.frozen_srv);
  g_ov.ctx->Draw(3, 0);
  g_ov.ctx->OMSetBlendState(g_ov.blend, nullptr, 0xffffffff);
  g_ov.ctx->PSSetShaderResources(0, 1, &g_ov.menu_srv);
  g_ov.ctx->Draw(3, 0);
  ID3D11ShaderResourceView* none = nullptr;
  g_ov.ctx->PSSetShaderResources(0, 1, &none);
  g_ov.ctx->SwapDeviceContextState(prev, nullptr);
  Release(prev);
  rtv->Release();
}

// TXKPC_SHOT: the back buffer as a 24-bit BMP.
void SaveShot(ID3D11Texture2D* bb, const std::string& file) {
  if (!g_ov.dev) return;
  D3D11_TEXTURE2D_DESC d;
  bb->GetDesc(&d);
  D3D11_TEXTURE2D_DESC sd = d;
  sd.SampleDesc = {1, 0};
  sd.Usage = D3D11_USAGE_STAGING;
  sd.BindFlags = 0;
  sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  sd.MiscFlags = 0;
  ID3D11Texture2D* st = nullptr;
  if (const HRESULT hr = g_ov.dev->CreateTexture2D(&sd, nullptr, &st); FAILED(hr)) {
    Log("shot %s: staging texture %08lx; %s\n", file.c_str(), hr, AddressSpace().c_str());
    return;
  }
  ID3D11DeviceContext* c = nullptr;
  g_ov.dev->GetImmediateContext(&c);
  if (d.SampleDesc.Count > 1) {
    Freeze(bb);
    c->CopyResource(st, g_ov.frozen);
  } else {
    c->CopyResource(st, bb);
  }
  D3D11_MAPPED_SUBRESOURCE m;
  if (SUCCEEDED(c->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
    const bool bgr = d.Format == DXGI_FORMAT_B8G8R8A8_UNORM || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    const int w = int(d.Width), h = int(d.Height), row = (w * 3 + 3) & ~3;
    std::vector<BYTE> out(size_t(row) * h);
    for (int y = 0; y < h; ++y) {
      const BYTE* s = static_cast<BYTE*>(m.pData) + size_t(y) * m.RowPitch;
      BYTE* o = out.data() + size_t(h - 1 - y) * row;
      for (int x = 0; x < w; ++x) {
        o[x * 3 + 0] = bgr ? s[x * 4 + 0] : s[x * 4 + 2];
        o[x * 3 + 1] = s[x * 4 + 1];
        o[x * 3 + 2] = bgr ? s[x * 4 + 2] : s[x * 4 + 0];
      }
    }
    c->Unmap(st, 0);
    if (FILE* f = std::fopen(file.c_str(), "wb")) {
      BITMAPFILEHEADER fh{};
      BITMAPINFOHEADER ih{};
      fh.bfType = 0x4d42;
      fh.bfOffBits = sizeof(fh) + sizeof(ih);
      fh.bfSize = DWORD(fh.bfOffBits + out.size());
      ih.biSize = sizeof(ih);
      ih.biWidth = w;
      ih.biHeight = h;
      ih.biPlanes = 1;
      ih.biBitCount = 24;
      std::fwrite(&fh, sizeof(fh), 1, f);
      std::fwrite(&ih, sizeof(ih), 1, f);
      std::fwrite(out.data(), 1, out.size(), f);
      std::fclose(f);
      Log("shot %llu: %s (%dx%d format %d)\n", (unsigned long long)g_presents, file.c_str(), w, h, int(d.Format));
    }
  }
  c->Release();
  st->Release();
}

void ShotsFor(IDXGISwapChain* sc) {
  for (const TestShot& s : g_shots)
    if (s.at == g_presents) {
      ID3D11Texture2D* bb = nullptr;
      if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb)))) {
        if (!g_ov.dev) sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_ov.dev));
        SaveShot(bb, s.file);
        bb->Release();
      }
    }
}

bool KeyDown(HWND hwnd, int vk) { return GetForegroundWindow() == hwnd && (GetAsyncKeyState(vk) & 0x8000); }

// The menu, until it has closed: the game waits in its Present meanwhile. Each frame: its window's messages, the pad
// (and the arrow keys / Enter / Esc while its window has the front), the menu, the frozen picture + the menu presented.
void RunMenu(IDXGISwapChain* sc, UINT sync, ID3D11Texture2D* bb_first) {
  DXGI_SWAP_CHAIN_DESC scd{};
  sc->GetDesc(&scd);
  const HWND hwnd = scd.OutputWindow;
  Freeze(bb_first);
  menu::Open();
  Log("menu open (present %llu)\n", (unsigned long long)g_presents);
  uint32_t prev_held = 0xffffffffu;   // (buttons held at the start are not new presses)
  bool quit = false;
  const uint64_t t0 = SDL_GetTicksNS();
  while (menu::Shown()) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) {
        PostQuitMessage(int(msg.wParam));
        quit = true;
        break;
      }
      // Typing in a text entry (the player name): characters, Backspace / Home / End, kept from the game.
      if (msg.message == WM_CHAR && msg.wParam >= 32 && msg.wParam < 127) {
        char text[2] = {char(msg.wParam), 0};
        SDL_Event e{};
        e.type = SDL_EVENT_TEXT_INPUT;
        e.text.text = text;
        if (menu::HandleEvent(e)) continue;
      }
      if (msg.message == WM_KEYDOWN && (msg.wParam == VK_BACK || msg.wParam == VK_HOME || msg.wParam == VK_END)) {
        SDL_Event e{};
        e.type = SDL_EVENT_KEY_DOWN;
        e.key.scancode = msg.wParam == VK_BACK ? SDL_SCANCODE_BACKSPACE
                         : msg.wParam == VK_HOME ? SDL_SCANCODE_HOME : SDL_SCANCODE_END;
        if (menu::HandleEvent(e)) continue;
      }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    if (quit) break;
    XINPUT_STATE st;
    ReadPad(&st);
    const XINPUT_GAMEPAD& g = st.Gamepad;
    const WORD w = g.wButtons;
    menu::Nav nav;
    nav.up = (w & XINPUT_GAMEPAD_DPAD_UP) || g.sThumbLY > 20000 || KeyDown(hwnd, VK_UP);
    nav.down = (w & XINPUT_GAMEPAD_DPAD_DOWN) || g.sThumbLY < -20000 || KeyDown(hwnd, VK_DOWN);
    nav.left = (w & XINPUT_GAMEPAD_DPAD_LEFT) || g.sThumbLX < -20000 || KeyDown(hwnd, VK_LEFT);
    nav.right = (w & XINPUT_GAMEPAD_DPAD_RIGHT) || g.sThumbLX > 20000 || KeyDown(hwnd, VK_RIGHT);
    nav.ok = (w & XINPUT_GAMEPAD_A) || KeyDown(hwnd, VK_RETURN);
    nav.back = (w & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) || KeyDown(hwnd, VK_ESCAPE);
    nav.cancel = (w & XINPUT_GAMEPAD_BACK) || KeyDown(hwnd, VK_ESCAPE);
    nav.reset = (w & XINPUT_GAMEPAD_Y) || KeyDown(hwnd, VK_DELETE);
    const uint32_t held = HeldBits(g);
    if (prev_held == 0xffffffffu) prev_held = held;
    const uint32_t pressed = held & ~prev_held;
    prev_held = held;
    for (int b = 0; b < controls::kButtonCount; ++b)
      if (pressed >> b & 1) { nav.new_button = b; break; }
    const int action = menu::Update(nav, SDL_GetTicksNS());
    if (action == menu::kQuit) {
      Log("menu: return to launcher\n");
      PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
    if (action == menu::kSaveState || action == menu::kLoadState) {
      const fs::path slot = SlotPath();
      const std::string file = slot.string();
      const std::string n = std::to_string(std::clamp(int(settings::Num("state_slot", 1)), 1, 5));
      std::error_code ec;
      if (action == menu::kSaveState) {
        fs::create_directories(slot.parent_path(), ec);
        const bool ok = arena::SaveFile(file.c_str());
        Log("save state: %s\n", ok ? "ok" : "FAILED");
        menu::Toast(ok ? "State saved in slot " + n : arena::g_why, SDL_GetTicksNS());
      } else {
        const bool ok = arena::LoadFile(file.c_str());
        Log("load state: %s\n", ok ? "ok" : "FAILED");
        if (ok) menu::Close();   // (back to the game at once)
        else menu::Toast(arena::g_why, SDL_GetTicksNS());
      }
    }
    if (action == kBonusRingsAction || action == kBonusPathAction) {
      if (InPlayNow()) {
        g_bonus_request = action == kBonusPathAction ? 1 : 0;
        menu::Close();
      } else {
        menu::Toast("Start a game first: this works during play", SDL_GetTicksNS());
      }
    }
    if (action == kPlayerNameAction)   // (ApplyPlayerName gives it to the game at the next Present)
      menu::Toast("Name saved: your scores use it now", SDL_GetTicksNS());
    if (action != menu::kNone) Log("menu action %d\n", action);
    settings::Reload();
    ApplyGain();
    ID3D11Texture2D* bb = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb)))) break;
    DrawOverlay(bb);
    bb->Release();
    ++g_presents;
    ShotsFor(sc);
    if (FAILED(g_real_present(sc, sync ? sync : 1, 0))) break;
    if (SDL_GetTicksNS() - t0 > 3600ull * 1000000000ull) break;   // (an hour: something is wrong)
  }
  if (menu::IsOpen()) menu::Close();
  // Buttons still held (B / Back / A that closed it) stay away from the game until let go.
  XINPUT_STATE st;
  ReadPad(&st);
  g_latch = HeldBits(st.Gamepad);
  g_prev_buttons = st.Gamepad.wButtons;
  Log("menu closed after %.1f s\n", (SDL_GetTicksNS() - t0) / 1e9);
}

// TXKPC_SHATTERLOG (research): see the comment inside.
void ShatterLog() {
  // TXKPC_SHATTERLOG=<n> (research, 2026-12-12: the level-end web shatter): every n Presents, when they change, the
  // web's "intact" flag (G+0x201d: cleared by the smash 0x4767c0, its fill drawn only while set), the claw's state
  // and the length of the shard list the smash fills (head G+0x6ad0, next at +0x10).
  if (static const int sl = std::getenv("TXKPC_SHATTERLOG") ? std::atoi(std::getenv("TXKPC_SHATTERLOG")) : 0;
      sl > 0 && g_presents % sl == 0) {
    __try {
      if (BYTE* g = GameObj()) {
        BYTE* c = *reinterpret_cast<BYTE**>(g + 0x680);
        const int state = c ? *reinterpret_cast<int*>(c + 0xfc) : -1;
        int shards = 0;
        for (BYTE* s = *reinterpret_cast<BYTE**>(g + 0x6ad0); s && shards < 100000; s = *reinterpret_cast<BYTE**>(s + 0x10))
          ++shards;
        // Released Ox heads (0x467f20: state +0xfc = 1, linked into the enemy list G+0x678, next at +0xc): each one's
        // class (vtable) when first seen, and how long it stays. (Plain arrays: no unwinding inside __try.)
        static BYTE* heads[64];
        static uint64_t since[64];
        static int nheads = 0;
        BYTE* cur[64];
        int ncur = 0, n = 0;
        for (BYTE* e = *reinterpret_cast<BYTE**>(g + 0x678); e && n < 2000 && ncur < 64;
             e = *reinterpret_cast<BYTE**>(e + 0xc), ++n)
          if (*reinterpret_cast<int*>(e + 0xfc) == 0x6f ||
              *reinterpret_cast<uintptr_t*>(e) - uintptr_t(GameBase()) + 0x400000 == 0x5134c4)
            cur[ncur++] = e;
        for (int k = 0; k < ncur; ++k) {
          bool known = false;
          for (int i = 0; i < nheads; ++i) known = known || heads[i] == cur[k];
          if (!known && nheads < 64) {
            heads[nheads] = cur[k];
            since[nheads++] = g_presents;
            Log("shatter %llu: enemy %p vtable %08x state %d dead %d appears\n", (unsigned long long)g_presents, cur[k],
                unsigned(*reinterpret_cast<uintptr_t*>(cur[k]) - uintptr_t(GameBase()) + 0x400000),
                *reinterpret_cast<int*>(cur[k] + 0xfc), cur[k][0x10c]);
            const float* gf = reinterpret_cast<const float*>(g + 0x40);
            const double* hd = reinterpret_cast<const double*>(cur[k]);
            Log("  game +40..+50 %g %g %g %g %g; head z(+30) %g v(+48) %g +90 %g +a8 %g\n", gf[0], gf[1], gf[2], gf[3],
                gf[4], hd[0x30 / 8], hd[0x48 / 8], hd[0x90 / 8], hd[0xa8 / 8]);
          }
        }
        for (int i = 0; i < nheads;) {
          bool still = false;
          for (int k = 0; k < ncur; ++k) still = still || cur[k] == heads[i];
          if (!still) {
            Log("shatter %llu: state-1 enemy %p gone after %llu frames\n", (unsigned long long)g_presents, heads[i],
                (unsigned long long)(g_presents - since[i]));
            heads[i] = heads[nheads - 1];
            since[i] = since[--nheads];
          } else {
            ++i;
          }
        }
        if (BYTE* w = g_web_obj; w && sl == 1) {
          const double* l0 = reinterpret_cast<const double*>(w + 0x28);
          const double* l3 = reinterpret_cast<const double*>(w + 0x28 + 3 * 0x18);
          const float* a = reinterpret_cast<const float*>(w + 0x740);
          Log("web %llu: intact %d +8 %d +c %d +1704 %d +1740 %d lane0 %.3f %.3f %.3f a %.3f lane3 %.3f %.3f %.3f a %.3f\n",
              (unsigned long long)g_presents, g[0x201d], *reinterpret_cast<int*>(w + 8),
              *reinterpret_cast<int*>(w + 0xc), *reinterpret_cast<int*>(w + 0x1704),
              *reinterpret_cast<int*>(w + 0x1740), l0[0], l0[1], l0[2], a[0], l3[0], l3[1], l3[2], a[3]);
        }
        {
          // (research: the enemy list by class and state, logged when it changes - "vtable:state" pairs)
          char buf[512];
          int len = 0, k = 0;
          for (BYTE* e = *reinterpret_cast<BYTE**>(g + 0x694); e && k < 40 && len < 480;
               e = *reinterpret_cast<BYTE**>(e + 0x10), ++k)
            len += std::snprintf(buf + len, sizeof(buf) - len, " %x:%d",
                                 unsigned(*reinterpret_cast<uintptr_t*>(e) - uintptr_t(GameBase()) + 0x400000),
                                 *reinterpret_cast<int*>(e + 0xfc));
          static char prev[512];
          if (std::strcmp(buf, prev) != 0) {
            Log("enemies %llu:%s\n", (unsigned long long)g_presents, buf);
            std::strcpy(prev, buf);
          }
        }
        static int last[3] = {-2, -2, -2};
        const int now[3] = {g[0x201d], state, shards};
        if (std::memcmp(now, last, sizeof(now)) != 0) {
          Log("shatter %llu: web intact %d, claw state %d, shards %d, level index %d\n", (unsigned long long)g_presents,
              now[0], now[1], now[2], *reinterpret_cast<int*>(g + 0x6f70));
          std::memcpy(last, now, sizeof(now));
        }
      }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
  }
}


// TXKPC_TEST_POKE=<present>:<offset hex>:<value>[:1],... (tests): write a 32-bit (or with :1 a byte) value into the
// game object ([0x59381c]) at that present. E.g. +6f84 = 1 starts a bonus round; +6f50's lowest bit picks its kind.
void TestPokes() {
  if (static const char* pk = std::getenv("TXKPC_TEST_POKE"); pk) {
    for (const char* s = pk; s && *s;) {
      char* e = nullptr;
      const uint64_t at = std::strtoull(s, &e, 10);
      const uint32_t off = (e && *e == ':') ? std::strtoul(e + 1, &e, 16) : 0;
      const long val = (e && *e == ':') ? std::strtol(e + 1, &e, 0) : 0;
      const bool byte = e && e[0] == ':' && e[1] == '1';
      if (at == g_presents) {
        if (BYTE* g = GameObj()) {
          if (byte) g[off] = BYTE(val); else std::memcpy(g + off, &val, 4);
          Log("test poke: game+%x = %ld\n", off, val);
        }
      }
      s = std::strchr(s, ',');
      if (s) ++s;
    }
  }
}

// ---- VR (TxK-Stereo-Capture.exe; see g_vr): each frame the game hands its eye picture (both eyes side by side in
// one texture, R8G8B8A8) to Frogacuda's bridge through TxkSubmit (txk_game_capture.dll, the exe's import): the hook
// runs the per-frame patches, the menu, and draws the menu into each eye before the bridge takes the picture.
// Eye fields of view from TxkConfigure's output (the game's own eye descriptions, which the bridge updates every frame
// from the headset): the menu is centred on each eye's axis, ~1.5 m away (a small shift towards the nose).
struct VrEyeTexture {   // (the Oculus 0.4.4 layout the bridge uses: game_capture.cpp EyeTexture)
  int api;
  int size_w, size_h;
  int vx, vy, vw, vh;
  int padding;
  ID3D11Texture2D* texture;
  ID3D11ShaderResourceView* view;
  BYTE reserved[24];
};
static_assert(sizeof(VrEyeTexture) == 64 && offsetof(VrEyeTexture, texture) == 32, "EyeTexture layout");
using VrSubmitFn = void(__cdecl*)(const void*, const void*, const VrEyeTexture*);
using VrConfigureFn = int(__cdecl*)(const void*, const void*, unsigned, const float*, BYTE*);
VrSubmitFn g_real_submit = nullptr;
VrConfigureFn g_real_configure = nullptr;
const BYTE* g_vr_eye_desc = nullptr;   // the game's 2 EyeDescriptions (56 bytes: int eye, fov up / down / left / right)
bool g_vr_we_paused = false;           // the menu paused the game (its Start): resume it on close
constexpr int kVrMenuW = 834, kVrMenuH = 900;   // the menu's canvas: exactly its panel (menu.cpp: 278 units of h / 300)

int __cdecl HookConfigure(const void* hmd, const void* rt, unsigned caps, const float* fovs, BYTE* out) {
  const int r = g_real_configure(hmd, rt, caps, fovs, out);
  g_vr_eye_desc = out;
  Log("VR: eye descriptions at %p\n", static_cast<void*>(out));
  return r;
}

void ReadVrSettings() {
  g_warp_vita = settings::Num("vr_warp_steer", 0) != 0;
  g_warp_drift = settings::Num("vr_warp_steer", 0) == 1;
}

// The game can be paused by its Start now: in play or a bonus round (screen mode 0), not paused, a claw.
bool VrPausable() {
  BYTE* g = GameObj();
  if (!g) return false;
  __try {
    return (*reinterpret_cast<uint32_t*>(g + 0x64) & 0xff) == 0 && *reinterpret_cast<void**>(g + 0x680) &&
           *reinterpret_cast<void**>(g + 0x944);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
bool VrPaused() {
  BYTE* g = GameObj();
  if (!g) return false;
  __try {
    return (*reinterpret_cast<uint32_t*>(g + 0x64) & 1) != 0;   // (bit 0: pause, 1: transition; the bridge's note)
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void VrInject(WORD buttons, int frames) {
  g_inject = buttons;
  g_inject_until = g_presents + uint64_t(frames);
}

BOOL CALLBACK CloseThreadWindow(HWND w, LPARAM found) {
  if (IsWindowVisible(w)) {
    PostMessageW(w, WM_CLOSE, 0, 0);
    *reinterpret_cast<bool*>(found) = true;
  }
  return TRUE;
}

// The menu's frame: Back opens it; the pad drives it; its actions.
void VrMenuStep() {
  XINPUT_STATE st;
  ReadPad(&st);
  const XINPUT_GAMEPAD& g = st.Gamepad;
  const WORD w = g.wButtons;
  const bool back_edge = (w & XINPUT_GAMEPAD_BACK) && !(g_prev_buttons & XINPUT_GAMEPAD_BACK);
  g_prev_buttons = w;
  static uint32_t prev_held = 0;
  static uint64_t opened_at = 0;
  if (!g_vr_menu_open) {
    if (!back_edge || menu::Shown()) return;
    const bool pausable = VrPausable();
    menu::SetPausedNote(pausable || VrPaused());
    menu::Open();
    g_vr_menu_open = true;
    g_vr_we_paused = false;
    opened_at = g_presents;
    prev_held = HeldBits(g);   // (held at the start: not new presses)
    if (pausable) VrInject(XINPUT_GAMEPAD_START, 4);
    Log("VR menu open (frame %llu)%s\n", (unsigned long long)g_presents, pausable ? ", pausing the game" : "");
    return;
  }
  if (g_presents == opened_at + 12 && g_inject == XINPUT_GAMEPAD_START) {   // (did the game take its pause?)
    g_vr_we_paused = VrPaused();
    Log("VR menu: game %s\n", g_vr_we_paused ? "paused" : "NOT paused by its Start");
  }
  const auto key = [](int vk) { return GameHasFocus() && (GetAsyncKeyState(vk) & 0x8000); };
  menu::Nav nav;
  nav.up = (w & XINPUT_GAMEPAD_DPAD_UP) || g.sThumbLY > 20000 || key(VK_UP);
  nav.down = (w & XINPUT_GAMEPAD_DPAD_DOWN) || g.sThumbLY < -20000 || key(VK_DOWN);
  nav.left = (w & XINPUT_GAMEPAD_DPAD_LEFT) || g.sThumbLX < -20000 || key(VK_LEFT);
  nav.right = (w & XINPUT_GAMEPAD_DPAD_RIGHT) || g.sThumbLX > 20000 || key(VK_RIGHT);
  nav.ok = (w & XINPUT_GAMEPAD_A) || key(VK_RETURN);
  nav.back = (w & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) || key(VK_ESCAPE);
  nav.cancel = (w & XINPUT_GAMEPAD_BACK) || key(VK_ESCAPE);
  nav.reset = (w & XINPUT_GAMEPAD_Y) || key(VK_DELETE);
  const uint32_t held = HeldBits(g);
  const uint32_t pressed = held & ~prev_held;
  prev_held = held;
  for (int b = 0; b < controls::kButtonCount; ++b)
    if (pressed >> b & 1) { nav.new_button = b; break; }
  const int action = menu::Update(nav, SDL_GetTicksNS());
  if (action == menu::kQuit) {
    Log("VR menu: return to launcher\n");
    bool found = false;
    EnumThreadWindows(GetCurrentThreadId(), CloseThreadWindow, reinterpret_cast<LPARAM>(&found));
    if (!found) PostQuitMessage(0);
  }
  if (action == kBonusRingsAction || action == kBonusPathAction) {
    if (InPlayNow() || (VrPaused() && g_vr_we_paused)) {
      g_bonus_request = action == kBonusPathAction ? 1 : 0;
      menu::Close();
    } else {
      menu::Toast("Start a game first: this works during play", SDL_GetTicksNS());
    }
  }
  if (action == kPlayerNameAction) menu::Toast("Name saved: your scores use it now", SDL_GetTicksNS());
  if (action != menu::kNone) Log("VR menu action %d\n", action);
  settings::Reload();
  ReadVrSettings();
  if (!menu::IsOpen()) {
    g_vr_menu_open = false;
    g_latch = held;   // (B / A that closed it stay away from the game until let go)
    if (g_vr_we_paused && VrPaused()) VrInject(XINPUT_GAMEPAD_START, 4);
    Log("VR menu closed after %llu frames%s\n", (unsigned long long)(g_presents - opened_at),
        g_vr_we_paused ? ", resuming the game" : "");
    g_vr_we_paused = false;
  }
}

// The menu into each eye of the game's picture.
void VrDrawMenu(const VrEyeTexture* eyes) {
  ID3D11Texture2D* tex = eyes[0].texture;
  if (!tex) return;
  if (!g_ov.dev) tex->GetDevice(&g_ov.dev);
  if (!g_ov.dev || !InitOverlayDevice()) return;
  if (!g_ov.menu_tex) {
    g_ov.mw = kVrMenuW;
    g_ov.mh = kVrMenuH;
    D3D11_TEXTURE2D_DESC md{};
    md.Width = UINT(g_ov.mw);
    md.Height = UINT(g_ov.mh);
    md.MipLevels = md.ArraySize = 1;
    md.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    md.SampleDesc = {1, 0};
    md.Usage = D3D11_USAGE_DYNAMIC;
    md.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    md.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(g_ov.dev->CreateTexture2D(&md, nullptr, &g_ov.menu_tex)) ||
        FAILED(g_ov.dev->CreateShaderResourceView(g_ov.menu_tex, nullptr, &g_ov.menu_srv))) {
      Log("VR menu: texture failed\n");
      g_ov.ok = false;
      return;
    }
    g_ov.surface = SDL_CreateSurface(g_ov.mw, g_ov.mh, SDL_PIXELFORMAT_RGBA32);
    g_ov.ren = g_ov.surface ? SDL_CreateSoftwareRenderer(g_ov.surface) : nullptr;
    if (!g_ov.ren) {
      Log("VR menu: software renderer: %s\n", SDL_GetError());
      g_ov.ok = false;
      return;
    }
    D3D11_TEXTURE2D_DESC d;
    tex->GetDesc(&d);
    Log("VR menu: eye picture %ux%u format %d; eye 0 viewport %d,%d %dx%d; fields of view %s\n", d.Width, d.Height,
        int(d.Format), eyes[0].vx, eyes[0].vy, eyes[0].vw, eyes[0].vh, g_vr_eye_desc ? "known" : "NOT known");
  }
  UploadMenu();
  ID3DDeviceContextState* prev = nullptr;
  g_ov.ctx->SwapDeviceContextState(g_ov.state, &prev);
  g_ov.ctx->IASetInputLayout(nullptr);
  g_ov.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  g_ov.ctx->VSSetShader(g_ov.vs, nullptr, 0);
  g_ov.ctx->PSSetShader(g_ov.ps, nullptr, 0);
  g_ov.ctx->PSSetSamplers(0, 1, &g_ov.sampler);
  g_ov.ctx->OMSetBlendState(g_ov.blend, nullptr, 0xffffffff);
  g_ov.ctx->PSSetShaderResources(0, 1, &g_ov.menu_srv);
  ID3D11Texture2D* rtv_tex = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  for (int i = 0; i < 2; ++i) {
    const VrEyeTexture& e = eyes[i];
    if (!e.texture || e.vw <= 0 || e.vh <= 0) continue;
    if (e.texture != rtv_tex) {
      Release(rtv);
      rtv_tex = e.texture;
      D3D11_TEXTURE2D_DESC d;
      e.texture->GetDesc(&d);
      D3D11_RENDER_TARGET_VIEW_DESC rd{};
      rd.Format = d.Format;
      rd.ViewDimension = d.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
      if (FAILED(g_ov.dev->CreateRenderTargetView(e.texture, &rd, &rtv))) rtv = nullptr;
    }
    if (!rtv) continue;
    float up = 1, down = 1, left = 1, right = 1;   // (tangents; the bridge writes the headset's)
    if (g_vr_eye_desc) {
      const float* f = reinterpret_cast<const float*>(g_vr_eye_desc + 56 * i + 4);
      if (f[0] > 0.1f && f[1] > 0.1f && f[2] > 0.1f && f[3] > 0.1f && f[0] < 8 && f[1] < 8 && f[2] < 8 && f[3] < 8)
        up = f[0], down = f[1], left = f[2], right = f[3];
    }
    const float ppx = e.vw / (left + right), ppy = e.vh / (up + down);   // pixels per tangent unit
    const float aspect = float(g_ov.mw) / float(g_ov.mh);
    // Half its height 0.55 (~29 degrees up and down), less if the eye sees less; 1.5 m away: each eye's picture of it
    // moved towards the nose by half the eyes' 64 mm over 1.5 m.
    const float half = std::min(0.55f, 0.92f * std::min({up, down, left / aspect, right / aspect}));
    const float shift = 0.032f / 1.5f * (i == 0 ? 1.f : -1.f);
    const float cx = e.vx + (left + shift) * ppx, cy = e.vy + up * ppy;
    const D3D11_VIEWPORT vp{cx - half * aspect * ppx, cy - half * ppy, 2 * half * aspect * ppx, 2 * half * ppy, 0, 1};
    g_ov.ctx->RSSetViewports(1, &vp);
    g_ov.ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ov.ctx->Draw(3, 0);
  }
  Release(rtv);
  ID3D11ShaderResourceView* none = nullptr;
  g_ov.ctx->PSSetShaderResources(0, 1, &none);
  g_ov.ctx->SwapDeviceContextState(prev, nullptr);
  Release(prev);
}

void __cdecl HookSubmit(const void* hmd, const void* poses, const VrEyeTexture* eyes) {
  ++g_presents;
  static bool first = true;
  if (first) {
    first = false;
    Log("VR: first frame through TxkSubmit\n");
    g_sdl_start = true;
  }
  ApplyGain();
  ReadVrSettings();
  TestPokes();
  StartBonusRequest();
  PatchRingsStickY();
  RingsVita();
  PatchLevelSelect();
  PatchWebFill();
  PatchOxDeath();
  PatchBonusMessage();
  ApplyPlayerName();
  if (eyes) {
    VrMenuStep();
    if (g_ov.ok || !g_ov.ctx) {
      if (menu::Shown()) VrDrawMenu(eyes);
      for (const TestShot& s : g_shots)
        if (s.at == g_presents && eyes[0].texture) {
          if (!g_ov.dev) eyes[0].texture->GetDevice(&g_ov.dev);
          SaveShot(eyes[0].texture, s.file);
        }
    }
  }
  g_real_submit(hmd, poses, eyes);
}

void InstallVr() {
  if (HookImport("txk_game_capture.dll", "TxkSubmit", reinterpret_cast<void*>(&HookSubmit),
                 reinterpret_cast<void**>(&g_real_submit)))
    Log("VR: TxkSubmit hooked\n");
  else
    Log("VR: TxkSubmit import NOT found: no menu / patches\n");
  if (HookImport("txk_game_capture.dll", "TxkConfigure", reinterpret_cast<void*>(&HookConfigure),
                 reinterpret_cast<void**>(&g_real_configure)))
    Log("VR: TxkConfigure hooked\n");
}

HRESULT STDMETHODCALLTYPE HookPresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
  probe_topo::OnPresent(sc, g_presents);
  static bool first = true;
  if (first) {
    first = false;
    Log("Present hooked: first call\n");
    arena::TakeBaseline();
    g_sdl_start = true;   // (other pads: from here on, see ReadSdlPad)
    XINPUT_GAMEPAD unused;
    ReadSdlPad(&unused);
    arena::Record(102, sc);
    ID3D11Texture2D* back = nullptr;   // kind 103: the swap chain's back buffer (an RTV may view it)
    if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back)))) {
      arena::Record(103, back);
      back->Release();
    }
  }
  ApplyGain();
  if (!(flags & DXGI_PRESENT_TEST)) {   // Back: the menu
    XINPUT_STATE pad;
    if (ReadPad(&pad)) {
      const WORD w = pad.Gamepad.wButtons;
      if ((w & XINPUT_GAMEPAD_BACK) && !(g_prev_buttons & XINPUT_GAMEPAD_BACK)) {
        g_menu_request = true;
        Log("Back at present %llu\n", (unsigned long long)g_presents);
      }
      g_prev_buttons = w;
    }
  }
  if (g_menu_request && !(flags & DXGI_PRESENT_TEST)) {
    g_menu_request = false;
    ID3D11Texture2D* bb = nullptr;
    const HRESULT hr = sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb));
    if (SUCCEEDED(hr)) {
      if (PrepareOverlay(sc, bb)) {
        RunMenu(sc, sync, bb);
        bb->Release();
        return S_OK;   // (the game's frame was shown under the menu)
      }
      Log("menu: the overlay could not be prepared\n");
      bb->Release();
    } else {
      Log("menu: GetBuffer %08lx\n", hr);
    }
  }
  if (!(flags & DXGI_PRESENT_TEST)) {
    ++g_presents;
    ShotsFor(sc);
    // TXKPC_TEST_LOAD=<present> (tests): load the menu's save slot then, as its Load state does.
    static const uint64_t test_load = std::getenv("TXKPC_TEST_LOAD") ? std::strtoull(std::getenv("TXKPC_TEST_LOAD"), nullptr, 10) : 0;
    if (test_load && g_presents == test_load)
      Log("test load state: %s\n", arena::LoadFile(SlotPath().string().c_str()) ? "ok" : arena::g_why.c_str());
    TestPokes();
    // TXKPC_TEST_NOP=<present>:<demo address hex>:<length>,... (research): NOP that many code bytes at that present.
    if (static const char* np = std::getenv("TXKPC_TEST_NOP"); np) {
      for (const char* s = np; s && *s;) {
        char* e = nullptr;
        const uint64_t at = std::strtoull(s, &e, 10);
        const uint32_t addr = (e && *e == ':') ? std::strtoul(e + 1, &e, 16) : 0;
        const int len = (e && *e == ':') ? int(std::strtol(e + 1, &e, 10)) : 0;
        if (at == g_presents && addr && len > 0 && len < 64) {
          BYTE* p = reinterpret_cast<BYTE*>(GameAddr(addr));
          DWORD old;
          if (VirtualProtect(p, len, PAGE_EXECUTE_READWRITE, &old)) {
            std::memset(p, 0x90, len);
            VirtualProtect(p, len, old, &old);
            FlushInstructionCache(GetCurrentProcess(), p, len);
            Log("test nop: %08x x %d\n", addr, len);
          }
        }
        s = std::strchr(s, ',');
        if (s) ++s;
      }
    }
    ShatterLog();
    // TXKPC_WARPLOG=<n> (research): every n Presents, the game's input fields and the claw's warp state.
    if (static const int wl = std::getenv("TXKPC_WARPLOG") ? std::atoi(std::getenv("TXKPC_WARPLOG")) : 0;
        wl > 0 && g_presents % wl == 0) {
      if (BYTE* g = GameObj()) {
        BYTE* c = *reinterpret_cast<BYTE**>(g + 0x680);
        auto F = [](BYTE* b, int o) { return *reinterpret_cast<float*>(b + o); };
        auto D = [](BYTE* b, int o) { return *reinterpret_cast<double*>(b + o); };
        if (c)
          Log("warp %llu: st %d g108 %.3f g10c %.3f g120 %.3f g124 %.3f g248 %.3f g250 %.3f g727c %.3f | c210 %.3f "
              "c218 %.3f c464 %.3f c468 %.3f c1c=g %d\n", (unsigned long long)g_presents,
              *reinterpret_cast<int*>(c + 0xfc), F(g, 0x108), F(g, 0x10c), F(g, 0x120), F(g, 0x124), D(g, 0x248),
              D(g, 0x250), F(g, 0x727c), D(c, 0x210), D(c, 0x218), F(c, 0x464), F(c, 0x468),
              *reinterpret_cast<BYTE**>(c + 0x1c) == g);
      }
    }
    // TXKPC_BONUSLOG=<n> (research): every n Presents during a bonus round, the bonus object's main fields.
    if (static const int bl = std::getenv("TXKPC_BONUSLOG") ? std::atoi(std::getenv("TXKPC_BONUSLOG")) : 0;
        bl > 0 && g_presents % bl == 0) {
      BYTE* g = GameObj();
      BYTE* b = g ? *reinterpret_cast<BYTE**>(g + 0x70c8) : nullptr;
      if (b) {
        auto F = [](BYTE* p, int o) { return *reinterpret_cast<float*>(p + o); };
        auto D = [](BYTE* p, int o) { return *reinterpret_cast<double*>(p + o); };
        Log("bonus %llu: kind %d sx %.2f sy %.2f | p %.3f %.3f %.3f v %.3f %.3f %.3f | 88 %.3f c8 %.3f d0 %.3f 60 %.3f "
            "b8 %.3f 18 %.3f 20 %.3f | fc %d\n", (unsigned long long)g_presents, *reinterpret_cast<int*>(b + 0xc),
            F(g, 0x108), F(g, 0x10c), D(b, 0x30), D(b, 0x38), D(b, 0x40), D(b, 0x70), D(b, 0x78), D(b, 0x80),
            D(b, 0x88), D(b, 0xc8), D(b, 0xd0), F(b, 0x60), F(b, 0xb8), D(b, 0x18), D(b, 0x20),
            *reinterpret_cast<int*>(g + 0x70c8 + 0) ? *reinterpret_cast<int*>(b + 0xfc) : 0);
        // rings course (+0xa88: 32-byte entries, type at +0x18; 3 = end): the type counts, once per round
        static BYTE* course_seen = nullptr;
        if (*reinterpret_cast<int*>(b + 0xc) == 0 && b != course_seen) {
          course_seen = b;
          const BYTE* list = *reinterpret_cast<BYTE**>(b + 0xa88);
          int count[10] = {}, n = 0;
          std::string seq;
          for (; list && n < 4000; ++n) {
            const int t = *reinterpret_cast<const int*>(list + 32 * n + 0x18);
            if (t >= 0 && t < 10) ++count[t];
            if (n < 200) seq += char('0' + (t >= 0 && t < 10 ? t : 9));
            if (t == 3) break;
          }
          Log("rings course: layout %d, %d entries; types 0-8: %d %d %d %d %d %d %d %d %d\n  %s\n",
              *reinterpret_cast<int*>(b + 0xa3c), n + 1, count[0], count[1], count[2], count[3], count[4], count[5],
              count[6], count[7], count[8], seq.c_str());
        }
        // the green path's rings (bonus +0x228 + 24 i: x, y, z doubles, 64 of them; current = [+0xa28] - 1) + roll
        const int cur = (*reinterpret_cast<int*>(b + 0xa28) - 1) & 63;
        auto R = [&](int i, int k) { return D(b, 0x228 + 24 * (i & 63) + 8 * k); };
        Log("path %llu: spin %.3f +%.4f a28 %d roll188 %.3f 1e0 %.3f | r0 %.3f %.3f %.3f | r4 %.3f %.3f %.3f | r16 %.3f %.3f %.3f\n",
            (unsigned long long)g_presents, F(b, 0x10), F(b, 0x14), cur, F(b, 0x188), F(b, 0x1e0), R(cur, 0), R(cur, 1), R(cur, 2),
            R(cur + 4, 0), R(cur + 4, 1), R(cur + 4, 2), R(cur + 16, 0), R(cur + 16, 1), R(cur + 16, 2));
      }
    }
    // TXKPC_TEST_SAVE=<present>:<file> (tests): save a state there.
    static const char* test_save = std::getenv("TXKPC_TEST_SAVE");
    if (test_save && std::strchr(test_save, ':') && g_presents == std::strtoull(test_save, nullptr, 10))
      Log("test save state: %s\n", arena::SaveFile(std::strchr(test_save, ':') + 1) ? "ok" : arena::g_why.c_str());
    ApplyCamera();
    StartBonusRequest();
    PatchRingsStickY();
    RingsVita();
    PatchLevelSelect();
    PatchWebFill();
    PatchOxDeath();
    PatchBonusMessage();
    ApplyPlayerName();
    KeepImport();
    arena::MusicReport();
    CamLog();
    probe::Tick(sc, g_presents);
    arena::DumpTick(g_presents);
    probe_d3d::Tick(g_presents);
  }
  return g_real_present(sc, sync, flags);
}

// The swap chains' Present (shared by all of them: one vtable in dxgi.dll), through a throwaway one.
bool g_hook_tried = false;
void HookPresentOnce() {
  if (g_hook_tried) return;
  g_hook_tried = true;
  WNDCLASSW wc{};
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = reinterpret_cast<HINSTANCE>(&__ImageBase);
  wc.lpszClassName = L"txkpc_probe";
  RegisterClassW(&wc);
  HWND w = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 16, 16, nullptr, nullptr, wc.hInstance, nullptr);
  DXGI_SWAP_CHAIN_DESC d{};
  d.BufferDesc.Width = d.BufferDesc.Height = 16;
  d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  d.SampleDesc.Count = 1;
  d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  d.BufferCount = 1;
  d.OutputWindow = w;
  d.Windowed = TRUE;
  d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
  IDXGISwapChain* sc = nullptr;
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  HMODULE d3d = LoadLibraryW(L"d3d11.dll");
  auto create = reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(GetProcAddress(d3d, "D3D11CreateDeviceAndSwapChain"));
  HRESULT hr = create ? create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &sc,
                               &dev, nullptr, &ctx)
                      : E_FAIL;
  if (SUCCEEDED(hr)) {
    void** vt = *reinterpret_cast<void***>(sc);
    DWORD old;
    VirtualProtect(&vt[8], sizeof(void*), PAGE_READWRITE, &old);
    g_real_present = reinterpret_cast<PresentFn>(vt[8]);
    vt[8] = reinterpret_cast<void*>(&HookPresent);
    VirtualProtect(&vt[8], sizeof(void*), old, &old);
    Log("Present hook installed\n");
  } else {
    Log("Present hook: probe swap chain failed %08lx\n", hr);
  }
  Release(sc);
  Release(ctx);
  Release(dev);
  DestroyWindow(w);
}

void Start() {
  wchar_t exe[MAX_PATH];
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  const fs::path game(exe);
  g_log = _wfopen((game.parent_path() / L"txkpc_helper.log").c_str(), L"w");
  g_active = (_wcsicmp(game.filename().c_str(), L"TxK-Desktop.exe") == 0 ||
              _wcsicmp(game.filename().c_str(), L"TxK-Desktop.fixed.exe") == 0) &&   // (arena.h: RelaunchFixed)
             !std::getenv("TXKPC_OFF") && !std::getenv("TXKPC_TEST_VR");
  // (TXKPC_TEST_VR=1, tests: the monitor game takes the VR pad path - VR itself needs a headset)
  g_vr_pads = (_wcsicmp(game.filename().c_str(), L"TxK-Stereo-Capture.exe") == 0 || std::getenv("TXKPC_TEST_VR")) &&
             !std::getenv("TXKPC_OFF");
  // (the helper's own work in VR needs the bridge's TxkSubmit: the real VR exe only, not TXKPC_TEST_VR)
  g_vr = g_vr_pads && !g_active && !std::getenv("TXKPC_VR_PADS_ONLY") && FindImport("txk_game_capture.dll", "TxkSubmit");
  Log("TxK PC beta helper: %ls at %p, %s\n", game.filename().c_str(), static_cast<void*>(GameBase()),
      g_active ? "menu on" : g_vr ? "VR: menu + fixes" : g_vr_pads ? "VR: pads only" : "forwarding only");
  if (g_vr_pads) {   // (as in monitor mode: the game's import on our function, out of reach of Steam's overlay)
    void* was = nullptr;
    if (HookImport("xinput1_3.dll", "#2", reinterpret_cast<void*>(&GameGetState), &was) ||
        HookImport("xinput1_3.dll", "XInputGetState", reinterpret_cast<void*>(&GameGetState), &was))
      Log("VR: XInputGetState import -> ours\n");
  }
  if (g_active || g_vr_pads) PatchSfxVolume();
  if (!g_active && !g_vr) return;
  g_udir = game.parent_path().parent_path().parent_path();
  settings::SetDefaultText(kDefaults);
  settings::Load((g_udir / "txkpc_settings.txt").string());
  if (g_vr) Log("save states: none in VR\n");
  else if (settings::Num("txkpc_states", 1) != 0) arena::Install();   // (before the game's runtime starts: it takes its heap)
  else Log("save states off (setting)\n");
  volume::Init(g_udir, "txkpc");
  Log("settings: %ls\n", (g_udir / "txkpc_settings.txt").c_str());
  InstallMenu();
  ParseTests();
  PatchPrompts();
  PatchClawStep();
  StartMouse();
  if (g_vr) {
    InstallVr();
    if (HookImport("fmod.dll", "FMOD_System_Create", reinterpret_cast<void*>(&HookSysCreate),
                   reinterpret_cast<void**>(&g_real_sys_create)))
      Log("FMOD_System_Create hooked\n");
    return;
  }
  InstallCamera();
  probe::Install();
  probe_d3d::Install();
  // TXKPC_TEST_DESKTOP=WxH (tests): the desktop size the game is told (the Deck's 1280x800 on a PC).
  if (const char* e = std::getenv("TXKPC_TEST_DESKTOP"); e && std::sscanf(e, "%dx%d", &g_test_w, &g_test_h) == 2 &&
      HookImport("txk_game_capture.dll", "_TxkDesktopRect@8", reinterpret_cast<void*>(&HookDesktopRect),
                 reinterpret_cast<void**>(&g_real_desktop_rect)))
    Log("desktop size for tests: %dx%d\n", g_test_w, g_test_h);
  {
    void* was = nullptr;
    if (HookImport("xinput1_3.dll", "#2", reinterpret_cast<void*>(&GameGetState), &was) ||
        HookImport("xinput1_3.dll", "XInputGetState", reinterpret_cast<void*>(&GameGetState), &was)) {
      g_xi_slot = FindImport("xinput1_3.dll", "#2");
      if (!g_xi_slot) g_xi_slot = FindImport("xinput1_3.dll", "XInputGetState");
      Log("XInputGetState import -> ours (was %p)\n", was);
      if (std::getenv("TXKPC_TEST_STEAM_DETOUR")) g_detour_later = was;
      if (std::getenv("TXKPC_TEST_OLD_IMPORT")) {   // (tests: the import left on the export, as before)
        DWORD old;
        VirtualProtect(g_xi_slot, sizeof(void*), PAGE_READWRITE, &old);
        *g_xi_slot = was;
        VirtualProtect(g_xi_slot, sizeof(void*), old, &old);
        g_xi_slot = nullptr;
        Log("test: XInputGetState import left on the export\n");
      }
    } else {
      Log("XInputGetState import not found\n");
    }
  }
  if (HookImport("fmod.dll", "FMOD_System_Create", reinterpret_cast<void*>(&HookSysCreate),
                 reinterpret_cast<void**>(&g_real_sys_create)))
    Log("FMOD_System_Create hooked\n");
}

DWORD WINAPI GameGetState(DWORD user, XINPUT_STATE* state) {
  if (g_vr) {   // (VR with the helper's work: the bindings, LB / RB, the menu's idle pad and its Start)
    if (user != 0) return ERROR_DEVICE_NOT_CONNECTED;
    static unsigned calls = 0;
    if (++calls == 1 || calls % 2000 == 0) Log("VR XInputGetState: %u calls, frame %llu\n", calls,
                                               (unsigned long long)g_presents);
    return GameState(state);
  }
  if (!g_active && g_vr_pads) {
    if (user != 0) return ERROR_DEVICE_NOT_CONNECTED;
    g_sdl_start = true;   // (no save states in VR: SDL may start at the first call)
    static unsigned calls = 0;
    if (++calls == 1 || calls % 2000 == 0) Log("VR XInputGetState: %u calls\n", calls);
    ReadPad(state);   // (none: an idle pad - still connected)
    return ERROR_SUCCESS;
  }
  if (!g_active) {
    GetStateFn f = RealGetState();
    return f ? f(user, state) : ERROR_DEVICE_NOT_CONNECTED;
  }
  HookPresentOnce();   // (here, not in DllMain: it makes a device and a window)
  static unsigned calls[4];
  if (user < 4 && (++calls[user] == 1 || calls[user] % 2000 == 0))
    Log("XInputGetState(%lu): %u calls, present %llu; %s\n", user, calls[user], (unsigned long long)g_presents,
        AddressSpace().c_str());
  if (user != 0) return ERROR_DEVICE_NOT_CONNECTED;
  return GameState(state);
}

}  // namespace

extern "C" {

DWORD WINAPI XInputGetState(DWORD user, XINPUT_STATE* state) { return GameGetState(user, state); }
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
    Start();
  }
  return TRUE;
}
