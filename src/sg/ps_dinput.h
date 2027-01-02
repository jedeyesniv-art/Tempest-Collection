// ps_dinput.h - a PlayStation pad for a game that reads pads through DirectInput and knows an Xbox pad's layout (Space
// Giraffe, Gridrunner Revolution: their d3d9.dll helpers), read by src/sg/pshid.h instead of DirectInput.
// WHY (2027-01-01, a Bluetooth DualSense dead in both games): once any program has asked the pad for its full report
// (0x31: Steam, SDL with rumble ...) DirectInput gets nothing from it until the pad is switched off. HID reads both kinds.
// Header only, Windows only.
#pragma once

#include "pshid.h"

namespace ps_dinput {

// The DirectInput device is a PlayStation pad (its USB vendor; name: what it is called, 260 chars, may be null).
inline bool IsSony(void* dev, char* name) {
  struct {   // (DIDEVICEINSTANCEA)
    DWORD size;
    GUID inst, product;
    DWORD type;
    char inst_name[260], product_name[260];
    GUID ff;
    WORD usage_page, usage;
  } info{};
  info.size = sizeof info;
  using InfoFn = HRESULT(STDMETHODCALLTYPE*)(void*, void*);
  const HRESULT hr = reinterpret_cast<InfoFn>((*reinterpret_cast<void***>(dev))[15])(dev, &info);
  if (name) lstrcpynA(name, SUCCEEDED(hr) ? info.product_name : "?", 260);
  return SUCCEEDED(hr) && (info.product.Data1 & 0xffff) == 0x054c;
}

// The pad into a DIJOYSTATE / DIJOYSTATE2 as DirectInput shows a 360 pad: X Y Z Rx Ry Rz (Z: left trigger one way, right
// the other; y down), the d-pad on POV 0, buttons A B X Y LB RB Back Start LS RS. lo / hi: the axes' range the game set;
// deadzone in percent (the rest rescaled, as DirectInput's own).
inline void Fill(const pshid::Pad& p, void* data, DWORD size, LONG lo, LONG hi, int deadzone) {
  if (size < 80) return;
  memset(data, 0, size);
  auto* l = static_cast<LONG*>(data);
  const float mid = (float(lo) + float(hi)) / 2, half = (float(hi) - float(lo)) / 2, dz = float(deadzone) / 100;
  auto axis = [&](float f) {
    f = f > 1 ? 1 : f < -1 ? -1 : f;
    f = f > dz ? (f - dz) / (1 - dz) : f < -dz ? (f + dz) / (1 - dz) : 0;
    return LONG(mid + f * half);
  };
  l[0] = axis(p.lx / 32767.f), l[1] = axis(-p.ly / 32767.f);
  l[2] = axis((int(p.lt) - int(p.rt)) / 255.f);
  l[3] = axis(p.rx / 32767.f), l[4] = axis(-p.ry / 32767.f);
  l[5] = axis(0);
  const bool up = p.buttons & 1, down = p.buttons & 2, left = p.buttons & 4, right = p.buttons & 8;
  DWORD pov = 0xFFFFFFFF;
  if (up) pov = right ? 4500 : left ? 31500 : 0;
  else if (down) pov = right ? 13500 : left ? 22500 : 18000;
  else if (right) pov = 9000;
  else if (left) pov = 27000;
  l[8] = LONG(pov), l[9] = l[10] = l[11] = -1;
  static const WORD kBit[10] = {0x1000, 0x2000, 0x4000, 0x8000, 0x0100, 0x0200, 0x0020, 0x0010, 0x0040, 0x0080};
  for (int i = 0; i < 10; ++i) static_cast<BYTE*>(data)[48 + i] = (p.buttons & kBit[i]) ? 0x80 : 0;
}

// Nothing pressed or pushed in the state DirectInput gave (an Xbox pad's).
inline bool AtRest(const void* data, LONG lo, LONG hi) {
  const auto* l = static_cast<const LONG*>(data);
  const LONG mid = (lo + hi) / 2, third = (hi - lo) / 6;
  for (int i = 0; i < 5; ++i)
    if (l[i] > mid + third || l[i] < mid - third) return false;
  if (LOWORD(l[8]) != 0xFFFF) return false;
  for (int i = 0; i < 32; ++i)
    if (static_cast<const BYTE*>(data)[48 + i] & 0x80) return false;
  return true;
}

// Which pad plays when the game's own is NOT the PlayStation one: Steam Input's virtual Xbox pad, which may be this pad
// again or another one's (a Steam Controller's) and silent. The game's own once it has moved, for good (so nothing
// passes Steam's overlay or its button layout); the PlayStation pad when it alone has been in use for 200 ms.
inline bool Plays(const pshid::Pad& p, bool given, const void* data, LONG lo, LONG hi) {
  static bool own = false, ps = false;
  static ULONGLONG since = 0;
  if (given && !AtRest(data, lo, hi)) own = true, ps = false;
  if (own || ps) return ps;
  const ULONGLONG now = GetTickCount64();
  if (!pshid::InUse(p)) since = 0;
  else if (!since) since = now;
  else if (now - since > 200) ps = true;
  return ps;
}

// The state the game asked for, from HID. sony: the game's pad is the PlayStation one; given: data holds DirectInput's
// state. False: DirectInput's stays.
inline bool State(bool sony, bool given, void* data, DWORD size, LONG lo, LONG hi, int deadzone) {
  pshid::Pad p;
  if (size < 80 || !pshid::Read(&p)) return false;
  DWORD pid = 0;
  GetWindowThreadProcessId(GetForegroundWindow(), &pid);
  if (pid != GetCurrentProcessId()) p = pshid::Pad{};
  if (!sony && !Plays(p, given, data, lo, hi)) return false;
  Fill(p, data, size, lo, hi, deadzone);
  return true;
}

}  // namespace ps_dinput
