// arena.h - the TxK PC beta's heap, made ours (for save states). The game's C runtime makes one private heap
// (HeapCreate at start-up) and every allocation of the game goes there (probe.h: ~104 MB live in play, ~1500
// allocations a second). Its HeapCreate / HeapAlloc / HeapReAlloc / HeapFree / HeapSize / HeapSetInformation imports are
// pointed here: that heap is served from one reserved address range of ours, so its whole state - the blocks and this
// allocator's own bookkeeping, which lives inside the range too - is one contiguous span: a save state copies it, a
// load writes it back (same addresses: every pointer in it stays right). Other heaps (the process heap) pass through.
//
// Allocator: 16-byte headers; size classes (16-byte steps to 1 KB, then 8 per octave); a free list per class; new
// blocks from a bump pointer; freed blocks back to their class (never split or merged: the game's pattern is many small
// short-lived blocks of a few sizes). Committed in 4 MB steps. One lock (the game has two worker threads).
// Included by txkpc_helper.cpp.
#pragma once

namespace arena {

constexpr size_t kReserve = size_t(1) << 30;   // 1 GB of address space (the exe is large address aware? see Install)
constexpr size_t kCommitStep = size_t(4) << 20;
constexpr int kClasses = 256;

struct Header {        // 16 bytes before each block
  uint32_t cls;        // size class
  uint32_t size;       // the size asked for (HeapSize)
  uint32_t magic;
  uint32_t next;       // free list link (offset from the base), when free
};
constexpr uint32_t kMagicUsed = 0x7a6b7550, kMagicFree = 0x46524545;

struct State {         // at the start of the range: saved and restored with it
  size_t bump;         // offset of the first unused byte
  size_t committed;
  uint32_t free_head[kClasses];
  uint64_t allocs, frees;
};

BYTE* g_base = nullptr;
State* g_st = nullptr;
HANDLE g_fake = nullptr;   // the handle the game got for its heap
SRWLOCK g_lock = SRWLOCK_INIT;
bool g_on = false;

size_t ClassSize(int c) {
  if (c < 64) return size_t(c + 1) * 16;   // 16 .. 1024
  const int o = (c - 64) / 8, k = (c - 64) % 8;
  return (size_t(1024) << o) + ((size_t(1024) << o) / 8) * size_t(k + 1);
}
int ClassOf(size_t n) {
  if (n <= 1024) return int((std::max<size_t>(n, 1) + 15) / 16) - 1;
  for (int c = 64; c < kClasses; ++c)
    if (ClassSize(c) >= n) return c;
  return -1;
}

bool CommitTo(size_t end) {
  while (g_st->committed < end) {
    if (g_st->committed + kCommitStep > kReserve) return false;
    if (!VirtualAlloc(g_base + g_st->committed, kCommitStep, MEM_COMMIT, PAGE_READWRITE)) return false;
    g_st->committed += kCommitStep;
  }
  return true;
}

void* AllocLocked(size_t n, bool zero) {
  const int c = ClassOf(n);
  if (c < 0) return nullptr;
  Header* h;
  if (uint32_t off = g_st->free_head[c]) {
    h = reinterpret_cast<Header*>(g_base + off);
    g_st->free_head[c] = h->next;
  } else {
    const size_t need = sizeof(Header) + ClassSize(c);
    if (!CommitTo(g_st->bump + need)) return nullptr;
    h = reinterpret_cast<Header*>(g_base + g_st->bump);
    g_st->bump += need;
    h->cls = uint32_t(c);
  }
  h->size = uint32_t(n);
  h->magic = kMagicUsed;
  h->next = 0;
  ++g_st->allocs;
  void* p = h + 1;
  if (zero) std::memset(p, 0, n);
  return p;
}
void FreeLocked(void* p) {
  Header* h = static_cast<Header*>(p) - 1;
  if (h->magic != kMagicUsed) return;   // (not ours / twice: ignored)
  h->magic = kMagicFree;
  h->next = g_st->free_head[h->cls];
  g_st->free_head[h->cls] = uint32_t(reinterpret_cast<BYTE*>(h) - g_base);
  ++g_st->frees;
}
bool Ours(const void* p) { return p >= g_base && p < g_base + kReserve; }

using HeapCreateFn = HANDLE(WINAPI*)(DWORD, SIZE_T, SIZE_T);
using HeapAllocFn = LPVOID(WINAPI*)(HANDLE, DWORD, SIZE_T);
using HeapFreeFn = BOOL(WINAPI*)(HANDLE, DWORD, LPVOID);
using HeapReAllocFn = LPVOID(WINAPI*)(HANDLE, DWORD, LPVOID, SIZE_T);
using HeapSizeFn = SIZE_T(WINAPI*)(HANDLE, DWORD, LPCVOID);
using HeapSetInfoFn = BOOL(WINAPI*)(HANDLE, HEAP_INFORMATION_CLASS, PVOID, SIZE_T);
HeapCreateFn r_create;
HeapAllocFn r_alloc;
HeapFreeFn r_free;
HeapReAllocFn r_realloc;
HeapSizeFn r_size;
HeapSetInfoFn r_setinfo;

HANDLE WINAPI Create(DWORD o, SIZE_T i, SIZE_T m) {
  if (g_fake) return r_create(o, i, m);   // (only the first one: the C runtime's)
  g_fake = reinterpret_cast<HANDLE>(uintptr_t(0x7a6b0000));
  Log("arena: the game's heap is ours (HeapCreate %lu %lu %lu)\n", o, (unsigned long)i, (unsigned long)m);
  return g_fake;
}
LPVOID WINAPI Alloc(HANDLE h, DWORD f, SIZE_T n) {
  if (h != g_fake) return r_alloc(h, f, n);
  AcquireSRWLockExclusive(&g_lock);
  void* p = AllocLocked(n, (f & HEAP_ZERO_MEMORY) != 0);
  ReleaseSRWLockExclusive(&g_lock);
  if (!p) Log("arena: OUT OF SPACE (%lu bytes)\n", (unsigned long)n);
  return p;
}
BOOL WINAPI Free(HANDLE h, DWORD f, LPVOID p) {
  if (h != g_fake) return r_free(h, f, p);
  if (!p) return TRUE;
  if (!Ours(p)) return FALSE;
  AcquireSRWLockExclusive(&g_lock);
  FreeLocked(p);
  ReleaseSRWLockExclusive(&g_lock);
  return TRUE;
}
SIZE_T WINAPI Size(HANDLE h, DWORD f, LPCVOID p) {
  if (h != g_fake) return r_size(h, f, p);
  if (!Ours(p)) return SIZE_T(-1);
  return (static_cast<const Header*>(p) - 1)->size;
}
LPVOID WINAPI ReAlloc(HANDLE h, DWORD f, LPVOID p, SIZE_T n) {
  if (h != g_fake) return r_realloc(h, f, p, n);
  if (!p) return Alloc(h, f, n);
  if (!Ours(p)) return nullptr;
  AcquireSRWLockExclusive(&g_lock);
  Header* hd = static_cast<Header*>(p) - 1;
  void* q = nullptr;
  if (n <= ClassSize(int(hd->cls))) {   // fits where it is
    if ((f & HEAP_ZERO_MEMORY) && n > hd->size) std::memset(static_cast<BYTE*>(p) + hd->size, 0, n - hd->size);
    hd->size = uint32_t(n);
    q = p;
  } else if (!(f & HEAP_REALLOC_IN_PLACE_ONLY)) {
    q = AllocLocked(n, (f & HEAP_ZERO_MEMORY) != 0);
    if (q) {
      std::memcpy(q, p, hd->size);
      FreeLocked(p);
    }
  }
  ReleaseSRWLockExclusive(&g_lock);
  return q;
}
BOOL WINAPI SetInfo(HANDLE h, HEAP_INFORMATION_CLASS c, PVOID i, SIZE_T n) {
  if (h == g_fake) return TRUE;
  return r_setinfo(h, c, i, n);
}

// Kept alive: a state saved earlier may hold pointers to D3D objects or FMOD sounds the game has let go of since
// (a level's buffers, the last track's stream). Every buffer / 2D texture / view the device makes gets one more
// reference that is never given back, and Sound::release does nothing: nothing an old state points at goes away.
// (Measured: no D3D objects are made during play; streams one per track: a small, bounded leak.)
using CreateBufferFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const D3D11_BUFFER_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Buffer**);
using CreateTex2DFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const D3D11_TEXTURE2D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**);
using CreateSrvFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, ID3D11Resource*, const D3D11_SHADER_RESOURCE_VIEW_DESC*, ID3D11ShaderResourceView**);
CreateBufferFn r_cbuf;
CreateTex2DFn r_ctex;
CreateSrvFn r_csrv;
long g_kept = 0;
HRESULT STDMETHODCALLTYPE KeepBuf(ID3D11Device* d, const D3D11_BUFFER_DESC* a, const D3D11_SUBRESOURCE_DATA* b, ID3D11Buffer** c) {
  const HRESULT hr = r_cbuf(d, a, b, c);
  if (SUCCEEDED(hr) && c && *c) { (*c)->AddRef(); ++g_kept; }
  return hr;
}
HRESULT STDMETHODCALLTYPE KeepTex(ID3D11Device* d, const D3D11_TEXTURE2D_DESC* a, const D3D11_SUBRESOURCE_DATA* b, ID3D11Texture2D** c) {
  const HRESULT hr = r_ctex(d, a, b, c);
  if (SUCCEEDED(hr) && c && *c) { (*c)->AddRef(); ++g_kept; }
  return hr;
}
HRESULT STDMETHODCALLTYPE KeepSrv(ID3D11Device* d, ID3D11Resource* a, const D3D11_SHADER_RESOURCE_VIEW_DESC* b, ID3D11ShaderResourceView** c) {
  const HRESULT hr = r_csrv(d, a, b, c);
  if (SUCCEEDED(hr) && c && *c) { (*c)->AddRef(); ++g_kept; }
  return hr;
}
using D3DCreateFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
                                     ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
D3DCreateFn r_d3dcreate;
HRESULT WINAPI D3DCreate(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE m, UINT f, const D3D_FEATURE_LEVEL* fl, UINT n,
                         UINT sdk, ID3D11Device** dev, D3D_FEATURE_LEVEL* got, ID3D11DeviceContext** ctx) {
  const HRESULT hr = r_d3dcreate(a, t, m, f, fl, n, sdk, dev, got, ctx);
  if (SUCCEEDED(hr) && dev && *dev && !r_cbuf) {
    void** vt = *reinterpret_cast<void***>(*dev);
    DWORD old;
    VirtualProtect(&vt[3], sizeof(void*) * 5, PAGE_READWRITE, &old);
    r_cbuf = reinterpret_cast<CreateBufferFn>(vt[3]);
    vt[3] = reinterpret_cast<void*>(&KeepBuf);
    r_ctex = reinterpret_cast<CreateTex2DFn>(vt[5]);
    vt[5] = reinterpret_cast<void*>(&KeepTex);
    r_csrv = reinterpret_cast<CreateSrvFn>(vt[7]);
    vt[7] = reinterpret_cast<void*>(&KeepSrv);
    VirtualProtect(&vt[3], sizeof(void*) * 5, old, &old);
    Log("arena: D3D objects kept alive from device creation\n");
  }
  return hr;
}
using SoundReleaseFn = int(WINAPI*)(void*);
SoundReleaseFn r_sound_release;
long g_releases_skipped = 0;
int WINAPI SoundRelease(void*) {
  ++g_releases_skipped;
  return 0;   // FMOD_OK, the sound stays
}

void Install() {
  if (!std::getenv("TXKPC_ARENA")) return;
  g_base = static_cast<BYTE*>(VirtualAlloc(nullptr, kReserve, MEM_RESERVE, PAGE_READWRITE));
  if (!g_base) { Log("arena: could not reserve %u MB\n", unsigned(kReserve >> 20)); return; }
  VirtualAlloc(g_base, kCommitStep, MEM_COMMIT, PAGE_READWRITE);
  g_st = reinterpret_cast<State*>(g_base);
  std::memset(g_st, 0, sizeof(State));
  g_st->committed = kCommitStep;
  g_st->bump = (sizeof(State) + 15) & ~size_t(15);
  bool ok = HookImport("kernel32.dll", "HeapCreate", reinterpret_cast<void*>(&Create), reinterpret_cast<void**>(&r_create));
  ok &= HookImport("kernel32.dll", "HeapAlloc", reinterpret_cast<void*>(&Alloc), reinterpret_cast<void**>(&r_alloc));
  ok &= HookImport("kernel32.dll", "HeapFree", reinterpret_cast<void*>(&Free), reinterpret_cast<void**>(&r_free));
  ok &= HookImport("kernel32.dll", "HeapReAlloc", reinterpret_cast<void*>(&ReAlloc), reinterpret_cast<void**>(&r_realloc));
  ok &= HookImport("kernel32.dll", "HeapSize", reinterpret_cast<void*>(&Size), reinterpret_cast<void**>(&r_size));
  ok &= HookImport("kernel32.dll", "HeapSetInformation", reinterpret_cast<void*>(&SetInfo), reinterpret_cast<void**>(&r_setinfo));
  if (HookImport("d3d11.dll", "D3D11CreateDevice", reinterpret_cast<void*>(&D3DCreate), reinterpret_cast<void**>(&r_d3dcreate)))
    Log("arena: D3D11CreateDevice hooked\n");
  if (HookImport("fmod.dll", "?release@Sound@FMOD@@QAG?AW4FMOD_RESULT@@XZ", reinterpret_cast<void*>(&SoundRelease),
                 reinterpret_cast<void**>(&r_sound_release)))
    Log("arena: Sound::release held back\n");
  g_on = ok;
  Log("arena: %s, %u MB reserved at %p\n", ok ? "on" : "NOT all hooked", unsigned(kReserve >> 20), g_base);
}

// ---- save states (prototype: in memory) ----
struct Snapshot {
  std::vector<BYTE> heap;   // [base, bump)
  std::vector<BYTE> data;   // the exe's .data (incl. its uninitialised part)
  bool valid = false;
};
Snapshot g_snap;

BYTE* DataSection(size_t* size) {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  auto* sec = IMAGE_FIRST_SECTION(nt);
  for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
    if (std::memcmp(sec[i].Name, ".data", 6) == 0) {
      *size = sec[i].Misc.VirtualSize;
      return base + sec[i].VirtualAddress;
    }
  return nullptr;
}

bool Save() {
  if (!g_on) return false;
  size_t dn = 0;
  BYTE* d = DataSection(&dn);
  if (!d) return false;
  AcquireSRWLockExclusive(&g_lock);
  g_snap.heap.assign(g_base, g_base + g_st->bump);
  g_snap.data.assign(d, d + dn);
  g_snap.valid = true;
  ReleaseSRWLockExclusive(&g_lock);
  Log("arena: saved %u KB heap + %u KB data (%llu allocs, %llu frees so far)\n", unsigned(g_snap.heap.size() >> 10),
      unsigned(dn >> 10), (unsigned long long)g_st->allocs, (unsigned long long)g_st->frees);
  return true;
}
bool Load() {
  if (!g_on || !g_snap.valid) return false;
  size_t dn = 0;
  BYTE* d = DataSection(&dn);
  if (!d || dn != g_snap.data.size()) return false;
  AcquireSRWLockExclusive(&g_lock);
  const size_t committed = g_st->committed;
  if (!CommitTo(g_snap.heap.size())) { ReleaseSRWLockExclusive(&g_lock); return false; }
  std::memcpy(g_base, g_snap.heap.data(), g_snap.heap.size());
  g_st->committed = std::max(committed, g_st->committed);   // (pages stay committed: the saved count may be lower)
  std::memcpy(d, g_snap.data.data(), dn);
  ReleaseSRWLockExclusive(&g_lock);
  Log("arena: loaded %u KB heap + %u KB data\n", unsigned(g_snap.heap.size() >> 10), unsigned(dn >> 10));
  return true;
}

}  // namespace arena
