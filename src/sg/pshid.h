// pshid.h - a PlayStation pad (DualSense, DualSense Edge, DualShock 4; USB or Bluetooth) read straight from HID, for
// our Windows-only helpers that read pads through XInput, which never sees one (pcvm: Deflex / Hover Bovver 2's
// ptc.dll; mrvr_helper: Minotaur Rescue VR). Owner 2026-12-15: DualSense support where we can. The SDL programs
// don't need this: SDL reads these pads itself.
//
// pshid::Read(&pad) gives the pad as XInput would (buttons in XInput's bits, sticks -32768..32767 with up positive,
// triggers 0..255); false while none is connected. A thread of ours reads the reports (started by the first Read;
// it looks for a pad every 2 s while it has none). hid.dll / setupapi.dll are loaded when needed (no link change).
// Header only (one copy a DLL), C++14, Windows only.
//
// The reports (as SDL's HIDAPI drivers read them):
//   DualSense USB 0x01 (from byte 1) and Bluetooth 0x31 (from byte 2): sticks LX LY RX RY, L2, R2, counter, then
//     the buttons (3 bytes).
//   DualSense Bluetooth 0x01 (its short report until something asks for the full one), DualShock 4 USB 0x01 (from
//     byte 1) and Bluetooth 0x11 (from byte 3): sticks, the buttons (3 bytes), L2, R2.
//   Buttons: byte 0 = the d-pad as a hat (0 up .. 7 up-left, 8 none) + square 0x10, cross 0x20, circle 0x40,
//   triangle 0x80; byte 1 = L1 R1 L2 R2 (digital) Create / Share, Options, L3, R3; byte 2 = PS 0x01, touchpad 0x02.
#pragma once

#include <windows.h>

#include <cstring>

namespace pshid {

struct Pad {
  WORD buttons;     // XInput's bits (XINPUT_GAMEPAD_A ...); the touchpad click is Back too
  BYTE lt, rt;
  SHORT lx, ly, rx, ry;
};

namespace detail {

// (the HID / SetupAPI parts used, declared here: no hidsdi.h / setupapi.h needed)
struct HiddAttributes { ULONG size; USHORT vendor, product, version; };
struct HidpCaps {
  USHORT usage, usage_page, input_len, output_len, feature_len, reserved[17];
  USHORT rest[10];
};
struct DevIfaceData { DWORD size; GUID cls; DWORD flags; ULONG_PTR reserved; };
struct DevIfaceDetail { DWORD size; WCHAR path[1]; };

struct Api {
  bool tried = false, ok = false;
  void(WINAPI* get_hid_guid)(GUID*) = nullptr;
  BOOLEAN(WINAPI* get_attributes)(HANDLE, HiddAttributes*) = nullptr;
  BOOLEAN(WINAPI* get_preparsed)(HANDLE, void**) = nullptr;
  BOOLEAN(WINAPI* free_preparsed)(void*) = nullptr;
  LONG(WINAPI* get_caps)(void*, HidpCaps*) = nullptr;
  void*(WINAPI* class_devs)(const GUID*, PCWSTR, HWND, DWORD) = nullptr;
  BOOL(WINAPI* enum_ifaces)(void*, void*, const GUID*, DWORD, DevIfaceData*) = nullptr;
  BOOL(WINAPI* iface_detail)(void*, DevIfaceData*, DevIfaceDetail*, DWORD, DWORD*, void*) = nullptr;
  BOOL(WINAPI* destroy_list)(void*) = nullptr;
};

inline Api& A() {
  static Api a;
  if (!a.tried) {
    a.tried = true;
    HMODULE hid = LoadLibraryW(L"hid.dll"), sapi = LoadLibraryW(L"setupapi.dll");
    if (!hid || !sapi) return a;
    auto get = [](HMODULE m, const char* n) { return reinterpret_cast<void*>(GetProcAddress(m, n)); };
    *reinterpret_cast<void**>(&a.get_hid_guid) = get(hid, "HidD_GetHidGuid");
    *reinterpret_cast<void**>(&a.get_attributes) = get(hid, "HidD_GetAttributes");
    *reinterpret_cast<void**>(&a.get_preparsed) = get(hid, "HidD_GetPreparsedData");
    *reinterpret_cast<void**>(&a.free_preparsed) = get(hid, "HidD_FreePreparsedData");
    *reinterpret_cast<void**>(&a.get_caps) = get(hid, "HidP_GetCaps");
    *reinterpret_cast<void**>(&a.class_devs) = get(sapi, "SetupDiGetClassDevsW");
    *reinterpret_cast<void**>(&a.enum_ifaces) = get(sapi, "SetupDiEnumDeviceInterfaces");
    *reinterpret_cast<void**>(&a.iface_detail) = get(sapi, "SetupDiGetDeviceInterfaceDetailW");
    *reinterpret_cast<void**>(&a.destroy_list) = get(sapi, "SetupDiDestroyDeviceInfoList");
    a.ok = a.get_hid_guid && a.get_attributes && a.get_preparsed && a.free_preparsed && a.get_caps && a.class_devs &&
           a.enum_ifaces && a.iface_detail && a.destroy_list;
  }
  return a;
}

struct State {
  SRWLOCK lock = SRWLOCK_INIT;
  Pad pad{};
  ULONGLONG last_ms = 0;   // the last report (0: none)
  bool started = false;
};

inline State& S() {
  static State s;
  return s;
}

inline bool IsDualSense(USHORT pid) { return pid == 0x0CE6 || pid == 0x0DF2; }
inline bool IsDualShock4(USHORT pid) { return pid == 0x05C4 || pid == 0x09CC || pid == 0x0BA0; }

// Opens the first PlayStation pad's gamepad collection; its report length in *len, DualSense or not in *ds5.
inline HANDLE Open(DWORD* len, bool* ds5) {
  Api& a = A();
  if (!a.ok) return INVALID_HANDLE_VALUE;
  GUID hid;
  a.get_hid_guid(&hid);
  void* list = a.class_devs(&hid, nullptr, nullptr, 0x2 | 0x10);   // DIGCF_PRESENT | DIGCF_DEVICEINTERFACE
  if (list == INVALID_HANDLE_VALUE || !list) return INVALID_HANDLE_VALUE;
  HANDLE found = INVALID_HANDLE_VALUE;
  for (DWORD i = 0; found == INVALID_HANDLE_VALUE; ++i) {
    DevIfaceData d{};
    d.size = sizeof(d);
    if (!a.enum_ifaces(list, nullptr, &hid, i, &d)) break;
    DWORD need = 0;
    a.iface_detail(list, &d, nullptr, 0, &need, nullptr);
    if (!need) continue;
    auto* det = static_cast<DevIfaceDetail*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, need));
    if (!det) break;
    det->size = sizeof(void*) == 8 ? 8 : 6;   // (the struct's fixed part, as SetupAPI wants it)
    if (a.iface_detail(list, &d, det, need, nullptr, nullptr)) {
      HANDLE h = CreateFileW(det->path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_EXISTING, 0, nullptr);
      if (h == INVALID_HANDLE_VALUE)   // (read-only is enough for us)
        h = CreateFileW(det->path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                        nullptr);
      if (h != INVALID_HANDLE_VALUE) {
        HiddAttributes at{};
        at.size = sizeof(at);
        bool want = a.get_attributes(h, &at) && at.vendor == 0x054C &&
                    (IsDualSense(at.product) || IsDualShock4(at.product));
        void* pp = nullptr;
        HidpCaps caps{};
        if (want && a.get_preparsed(h, &pp)) {
          want = a.get_caps(pp, &caps) >= 0 && caps.usage_page == 1 && caps.usage == 5 && caps.input_len >= 10;
          a.free_preparsed(pp);
        } else {
          want = false;
        }
        if (want) {
          found = h, *len = caps.input_len, *ds5 = IsDualSense(at.product);
        } else {
          CloseHandle(h);
        }
      }
    }
    HeapFree(GetProcessHeap(), 0, det);
  }
  a.destroy_list(list);
  return found;
}

inline SHORT Axis(BYTE v, bool up) {
  int x = (int(v) - 128) * 258;
  if (up) x = -x - 1;
  return SHORT(x < -32768 ? -32768 : x > 32767 ? 32767 : x);
}

// One report into the pad; false if it isn't a state report we know.
inline bool Parse(const BYTE* r, DWORD n, DWORD len, bool ds5, Pad* out) {
  const BYTE* p = nullptr;
  bool full = false;   // the DualSense's full layout (triggers before the buttons)
  if (ds5 && r[0] == 0x01 && len == 64) p = r + 1, full = true;   // USB
  else if (ds5 && r[0] == 0x31) p = r + 2, full = true;           // Bluetooth, full
  else if (r[0] == 0x01) p = r + 1;                               // Bluetooth short; DualShock 4 USB
  else if (!ds5 && r[0] == 0x11) p = r + 3;                       // DualShock 4 Bluetooth
  if (!p || DWORD(p - r) + 10 > n) return false;
  const BYTE b0 = full ? p[7] : p[4], b1 = full ? p[8] : p[5], b2 = full ? p[9] : p[6];
  const BYTE l2 = full ? p[4] : p[7], r2 = full ? p[5] : p[8];
  static const WORD kHat[9] = {0x0001, 0x0009, 0x0008, 0x000A, 0x0002, 0x0006, 0x0004, 0x0005, 0};
  WORD w = kHat[(b0 & 0x0F) < 9 ? (b0 & 0x0F) : 8];
  if (b0 & 0x20) w |= 0x1000;   // cross: A
  if (b0 & 0x40) w |= 0x2000;   // circle: B
  if (b0 & 0x10) w |= 0x4000;   // square: X
  if (b0 & 0x80) w |= 0x8000;   // triangle: Y
  if (b1 & 0x01) w |= 0x0100;   // L1
  if (b1 & 0x02) w |= 0x0200;   // R1
  if (b1 & 0x10) w |= 0x0020;   // Create / Share: Back
  if (b1 & 0x20) w |= 0x0010;   // Options: Start
  if (b1 & 0x40) w |= 0x0040;   // L3
  if (b1 & 0x80) w |= 0x0080;   // R3
  if (b2 & 0x02) w |= 0x0020;   // the touchpad's click: Back too (the bigger button)
  out->buttons = w;
  out->lt = l2, out->rt = r2;
  out->lx = Axis(p[0], false), out->ly = Axis(p[1], true);
  out->rx = Axis(p[2], false), out->ry = Axis(p[3], true);
  return true;
}

inline DWORD WINAPI Reader(void*) {
  for (;;) {
    DWORD len = 0;
    bool ds5 = false;
    HANDLE h = Open(&len, &ds5);
    if (h == INVALID_HANDLE_VALUE) {
      Sleep(2000);
      continue;
    }
    BYTE buf[128];
    if (len > sizeof(buf)) len = sizeof(buf);
    for (;;) {
      DWORD got = 0;
      if (!ReadFile(h, buf, len, &got, nullptr) || got == 0) break;   // (unplugged)
      Pad p{};
      if (!Parse(buf, got, len, ds5, &p)) continue;
      State& s = S();
      AcquireSRWLockExclusive(&s.lock);
      s.pad = p;
      s.last_ms = GetTickCount64();
      ReleaseSRWLockExclusive(&s.lock);
    }
    CloseHandle(h);
    State& s = S();
    AcquireSRWLockExclusive(&s.lock);
    s.last_ms = 0;
    ReleaseSRWLockExclusive(&s.lock);
  }
}

}  // namespace detail

// The PlayStation pad now; false while none is connected (or it sent nothing for half a second).
inline bool Read(Pad* out) {
  detail::State& s = detail::S();
  if (!s.started) {
    s.started = true;
    if (HANDLE t = CreateThread(nullptr, 0, detail::Reader, nullptr, 0, nullptr)) CloseHandle(t);
  }
  AcquireSRWLockShared(&s.lock);
  const bool live = s.last_ms && GetTickCount64() - s.last_ms < 500;
  if (live) *out = s.pad;
  ReleaseSRWLockShared(&s.lock);
  return live;
}

// Something on it is in use (a button, a stick past a third, a trigger past half).
inline bool InUse(const Pad& p) {
  auto past = [](SHORT v) { return v > 10900 || v < -10900; };
  return p.buttons || p.lt > 128 || p.rt > 128 || past(p.lx) || past(p.ly) || past(p.rx) || past(p.ry);
}

}  // namespace pshid
