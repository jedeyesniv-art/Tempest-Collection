// probe_topo.h - TXKPC_PROBE_TOPO=1 (research, 2026-12-12: "particles quite faint" - the PS Vita's were 1-px points
// until 2026-11-24, see NOTES "TxK point sprites"). Hooks the immediate context's vtable (IASetPrimitiveTopology,
// GSSetShader, Draw, DrawIndexed, DrawInstanced, DrawIndexedInstanced) and logs, about once a second from Present,
// the draws and vertices of the last frame by topology, and how many of them had a geometry shader bound (which is
// how D3D11 can grow a point into a quad: D3D11 itself has no point size, points are 1 pixel).
#pragma once

namespace probe_topo {

using TopoFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, D3D11_PRIMITIVE_TOPOLOGY);
using GsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11GeometryShader*, ID3D11ClassInstance* const*, UINT);
using DrawFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
using DrawIdxFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
using DrawInstFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
using DrawIdxInstFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
using ExecFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11CommandList*, BOOL);
using AutoFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
ExecFn r_exec;
using IndirFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*, UINT);
IndirFn r_ind1, r_ind2;
long g_ind = 0;
void STDMETHODCALLTYPE Ind1(ID3D11DeviceContext* c, ID3D11Buffer* b, UINT o) { ++g_ind; r_ind1(c, b, o); }
void STDMETHODCALLTYPE Ind2(ID3D11DeviceContext* c, ID3D11Buffer* b, UINT o) { ++g_ind; r_ind2(c, b, o); }
AutoFn r_auto;
long g_execs = 0, g_autos = 0, g_topos = 0;
void STDMETHODCALLTYPE Exec(ID3D11DeviceContext* c, ID3D11CommandList* l, BOOL r) { ++g_execs; r_exec(c, l, r); }
void STDMETHODCALLTYPE DrawAuto(ID3D11DeviceContext* c) { ++g_autos; r_auto(c); }
TopoFn r_topo;
GsFn r_gs;
DrawFn r_draw;
DrawIdxFn r_drawidx;
DrawInstFn r_drawinst;
DrawIdxInstFn r_drawidxinst;
int g_topo = 0;
bool g_gs = false;
long g_draws[64][2], g_verts[64][2];   // [topology][gs bound]
bool g_on = false;
void** g_vt = nullptr;

void Count(UINT verts) {
  const int t = g_topo & 63;
  ++g_draws[t][g_gs];
  g_verts[t][g_gs] += verts;
}
void STDMETHODCALLTYPE Topo(ID3D11DeviceContext* c, D3D11_PRIMITIVE_TOPOLOGY t) {
  ++g_topos;
  g_topo = int(t);
  ++g_draws[g_topo & 63][0];
  static const char* hide = std::getenv("TXKPC_PROBE_TOPO");
  if (hide && hide[0] == 'p' && t == D3D11_PRIMITIVE_TOPOLOGY_POINTLIST) t = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;   // (test: points drawn as nothing)
  if (hide && hide[0] == 'l' && t == D3D11_PRIMITIVE_TOPOLOGY_LINELIST) t = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  r_topo(c, t);
}
void STDMETHODCALLTYPE Gs(ID3D11DeviceContext* c, ID3D11GeometryShader* s, ID3D11ClassInstance* const* ci, UINT n) {
  g_gs = s != nullptr;
  r_gs(c, s, ci, n);
}
void STDMETHODCALLTYPE Draw(ID3D11DeviceContext* c, UINT n, UINT s) { Count(n); r_draw(c, n, s); }
void STDMETHODCALLTYPE DrawIdx(ID3D11DeviceContext* c, UINT n, UINT s, INT b) { Count(n); r_drawidx(c, n, s, b); }
void STDMETHODCALLTYPE DrawInst(ID3D11DeviceContext* c, UINT n, UINT i, UINT s, UINT si) {
  Count(n * i);
  r_drawinst(c, n, i, s, si);
}
void STDMETHODCALLTYPE DrawIdxInst(ID3D11DeviceContext* c, UINT n, UINT i, UINT s, INT b, UINT si) {
  Count(n * i);
  r_drawidxinst(c, n, i, s, b, si);
}

template <typename F>
void Swap(void** vt, int i, F mine, F& orig) {
  DWORD old;
  VirtualProtect(&vt[i], sizeof(void*), PAGE_READWRITE, &old);
  orig = reinterpret_cast<F>(vt[i]);
  vt[i] = reinterpret_cast<void*>(mine);
  VirtualProtect(&vt[i], sizeof(void*), old, &old);
}

// From Present: installs once, then logs the frame just ended every 60 Presents and clears.
void OnPresent(IDXGISwapChain* sc, uint64_t presents) {
  static const bool want = std::getenv("TXKPC_PROBE_TOPO") != nullptr;
  if (!want) return;
  if (!g_on) {
    g_on = true;
    ID3D11Device* dev = nullptr;
    if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev)))) return;
    Log("probe topo: swap chain device %p, game's first device %p\n", dev, arena::g_device);
    if (arena::g_device && arena::g_device != dev) {
      dev->Release();
      dev = arena::g_device;
      dev->AddRef();
    }
    ID3D11DeviceContext* c = nullptr;
    dev->GetImmediateContext(&c);
    Log("probe topo: immediate context %p, the game's %p\n", c, arena::g_game_ctx);
    if (arena::g_game_ctx && arena::g_game_ctx != c) {
      c->Release();
      c = arena::g_game_ctx;
      c->AddRef();
    }
    void** vt = *reinterpret_cast<void***>(c);
    g_vt = vt;
    Swap(vt, 12, &DrawIdx, r_drawidx);
    Swap(vt, 13, &Draw, r_draw);
    Swap(vt, 20, &DrawIdxInst, r_drawidxinst);
    Swap(vt, 21, &DrawInst, r_drawinst);
    Swap(vt, 23, &Gs, r_gs);
    Swap(vt, 24, &Topo, r_topo);
    Swap(vt, 38, &DrawAuto, r_auto);
    Swap(vt, 58, &Exec, r_exec);
    Swap(vt, 39, &Ind1, r_ind1);
    Swap(vt, 40, &Ind2, r_ind2);
    Log("probe topo: context %p vtable %p draw %p\n", c, vt, reinterpret_cast<void*>(r_draw));
    c->Release();
    dev->Release();
    Log("probe topo: context hooked\n");
    return;
  }
  if (presents % 60 == 0) {
    char buf[600];
    int len = 0;
    for (int t = 0; t < 64; ++t)
      for (int g = 0; g < 2; ++g)
        if (g_draws[t][g] && len < 560)
          len += std::snprintf(buf + len, sizeof(buf) - len, " topo%d%s: set %ld / drawn %ld verts", t, g ? "+gs" : "",
                               g_draws[t][g], g_verts[t][g]);
    if (g_vt) Log("probe topo: vt[12] %p vt[13] %p (ours %p %p)\n", g_vt[12], g_vt[13], reinterpret_cast<void*>(&DrawIdx), reinterpret_cast<void*>(&Draw));
    Log("probe topo %llu: topo calls %ld indirect %ld exec %ld auto %ld%s\n", (unsigned long long)presents, g_topos, g_ind, g_execs, g_autos, buf);
  }
  std::memset(g_draws, 0, sizeof(g_draws));
  std::memset(g_verts, 0, sizeof(g_verts));
  g_execs = g_autos = g_topos = g_ind = 0;
}

}  // namespace probe_topo
