// t2kn_gpu.cpp - see t2kn_gpu.h. The parts follow Frogacuda's TriangleGpu (app/triangle_gpu.h) one for one; where his
// Direct3D 11 code is mirrored, his comments' reasoning holds here too.
#include "t2kn_gpu.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

#include "gpu_shaders.h"
#include "object_scanout.h"
#include "shaders/t2kn_blade.dxil.h"
#include "shaders/t2kn_blade.spirv.h"
#include "shaders/t2kn_ground.dxil.h"
#include "shaders/t2kn_ground.spirv.h"
#include "shaders/t2kn_menu.dxil.h"
#include "shaders/t2kn_menu.spirv.h"
#include "shaders/t2kn_feedback.dxil.h"
#include "shaders/t2kn_feedback.spirv.h"
#include "shaders/t2kn_glow.dxil.h"
#include "shaders/t2kn_glow.spirv.h"
#include "shaders/t2kn_scan.dxil.h"
#include "shaders/t2kn_scan.spirv.h"

using namespace tempest2000;

namespace t2kn_gpu {
namespace {

constexpr unsigned kWidth = 384, kHeight = 280;   // a Jaguar framebuffer (cells)

SDL_GPUTexture* GpuTexture(SDL_Texture* t) {
  return t ? static_cast<SDL_GPUTexture*>(
                 SDL_GetPointerProperty(SDL_GetTextureProperties(t), SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr))
           : nullptr;
}

// Sets a render target for a scope and puts the previous one back.
unsigned g_targets = 0;
unsigned g_freed[5] = {};   // textures let go per picture: pages, map, upload, logo, ink (T2KN_FRAMETIMES)   // render target changes (T2KN_FRAMETIMES)
struct TargetScope {
  SDL_Renderer* ren;
  SDL_Texture* was;
  TargetScope(SDL_Renderer* r, SDL_Texture* t) : ren(r), was(SDL_GetRenderTarget(r)) { SDL_SetRenderTarget(r, t); ++g_targets; }
  ~TargetScope() { SDL_SetRenderTarget(ren, was); }
};

class Gpu;

// Time spent per kind of call (T2KN_FRAMETIMES: reported with each slow picture, then reset).
enum TimeKind { kDraw, kScan, kText, kRead, kErase, kNew, kStore, kFeedback, kSpecial, kUpload, kKinds };
uint64_t g_time[kKinds] = {};
unsigned g_new_states = 0, g_new_textures = 0;   // made since the last report
struct Timed {
  TimeKind k;
  uint64_t t0 = SDL_GetTicksNS();
  explicit Timed(TimeKind kind) : k(kind) {}
  ~Timed() { g_time[k] += SDL_GetTicksNS() - t0; }
};
// Counts of the costly calls (T2KN_GPU_STATS=1: logged when the rasterizer goes).
struct Stats { uint64_t warps = 0, stores = 0, logos = 0, pages = 0, clones = 0, draws = 0, begins = 0, texts = 0, erases = 0, reads = 0, downloads = 0, scans = 0, blades = 0, shots = 0, grounds = 0, menus = 0; };
Stats g_stats;

struct Picture final : RasterPicture {
  SDL_Renderer* ren = nullptr;
  SDL_Texture* tex = nullptr;
  SDL_Texture* light = nullptr;   // the light layer's picture (or null)
  bool has_light = false;         // this scan made one
  unsigned width = 0, height = 0;
  ~Picture() override {
    if (tex) SDL_DestroyTexture(tex);
    if (light) SDL_DestroyTexture(light);
  }
  void download(std::vector<uint32_t>& rgb) const override {
    ++g_stats.downloads;
    rgb.assign(size_t(width) * height, 0);
    TargetScope target(ren, tex);
    SDL_Surface* s = SDL_RenderReadPixels(ren, nullptr);
    if (!s) return;
    if (SDL_Surface* c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_ARGB8888)) {
      for (unsigned y = 0; y < height && y < unsigned(c->h); ++y) {
        const auto* row = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(c->pixels) + size_t(y) * c->pitch);
        for (unsigned x = 0; x < width && x < unsigned(c->w); ++x) rgb[size_t(y) * width + x] = row[x] & 0xffffff;
      }
      SDL_DestroySurface(c);
    }
    SDL_DestroySurface(s);
  }
};

struct Text final : RasterText {
  std::vector<uint32_t> buffer;
  unsigned w = 0, h = 0;
};

struct Page final : RasterPage {
  Gpu& owner;
  SDL_Texture* tex;
  SDL_Texture* light;   // the light layer (Look::light_layer), else null
  unsigned scale, bottom = 0;
  Page(Gpu& o, SDL_Texture* t, SDL_Texture* l, unsigned s) : owner(o), tex(t), light(l), scale(s) {}
  ~Page() override;
  std::shared_ptr<RasterPage> clone() override;
  unsigned drawn_rows() const override { return bottom; }
  std::shared_ptr<RasterText> begin_text(unsigned w, unsigned h) override {
    ++g_stats.begins;
    auto t = std::make_shared<Text>();
    t->w = w, t->h = h;
    t->buffer.assign(size_t(w) * h, 0);
    t->pixels = t->buffer.data();
    t->pitch = w;
    t->bounds = {w, h, 0, 0};
    return t;
  }
  void finish_text(RasterText& text) override;
  void erase(std::span<const PageRect> areas) override;
  void read(const std::function<void(const uint32_t*, size_t)>& consume) override;
};

class Gpu final : public TriangleRasterizer, public FeedbackShader {
 public:
  SDL_Renderer* ren;
  SDL_GPUDevice* device;
  Style style = Style::frogacuda;
  Look look;
  std::array<SDL_Texture*, 7> soft{};   // dot shapes: 0 a cone (stars), 1..6 a solid disc with a soft rim (0.3 .. 0.9 solid)
  SDL_GPURenderState* glow = nullptr;
  SDL_GPUShader* glow_shader = nullptr;
  SDL_GPUShader* scan_shader = nullptr;
  SDL_GPUSampler* point = nullptr;
  SDL_Texture* white = nullptr;   // the textured vertex path (uv passed through); triangles' colour x white
  SDL_Texture* blank = nullptr;   // an unused page binding
  // The scan maps (two texels a record), a few per width, used in turn: a picture scans at more than one width
  // (pages, sides), and one shared map was re-made and re-filled between draws still queued (a driver stall).
  struct ScanMap {
    SDL_Texture* tex = nullptr;
    int h = 0;
  };
  std::map<int, std::array<ScanMap, 4>> maps;
  std::map<int, unsigned> map_turn;
  SDL_Texture* ink = nullptr;     // text upload
  int ink_w = 0, ink_h = 0;
  std::vector<uint32_t> map_rows;
  std::map<std::array<SDL_GPUTexture*, 9>, SDL_GPURenderState*> scan_states;
  std::map<std::array<SDL_GPUTexture*, 9>, uint64_t> scan_used;   // the scan that last used it
  uint64_t scan_count = 0;
  std::vector<SDL_GPURenderState*> warm_states;   // WarmPipelines' own (kept to the end: drawn with at start-up)
  std::vector<std::pair<unsigned, SDL_Texture*>> free_pages;   // (scale, texture)
  std::vector<std::shared_ptr<Picture>> pictures;
  // feedback: his pass's shader, its render states by prior picture, the inputs held for evaluate
  SDL_GPUShader* feedback_shader = nullptr;
  std::map<SDL_GPUTexture*, SDL_GPURenderState*> feedback_states;
  FrameImage fb_source, fb_prior;
  SDL_Texture* fb_upload[2] = {};   // CPU pictures brought up (source, prior)
  SDL_Texture* logo = nullptr;      // the title logo (premultiplied)
  // his special effects (draw_blade, draw_shot, ground_plane, menu_warp)
  SDL_GPUShader* blade_shader = nullptr;
  SDL_GPUShader* ground_shader = nullptr;
  SDL_GPUShader* menu_shader = nullptr;
  SDL_GPURenderState* blade_state = nullptr;
  SDL_GPURenderState* ground_state = nullptr;
  SDL_GPURenderState* menu_state = nullptr;   // bound to menu_lines
  std::map<unsigned, SDL_Texture*> shots;     // his shot sprites by variant (premultiplied, with their halo)
  SDL_Texture* ground_art = nullptr;
  const uint8_t* ground_from = nullptr;
  SDL_Texture* menu_art = nullptr;            // the menu picture, 320 x 240
  SDL_Texture* menu_lines = nullptr;          // 3 x rows: the lines' floats
  int menu_lines_h = 0;
  SDL_Texture* smooth = nullptr;              // his triangles drawn at twice the page's size (4 samples a pixel)
  const uint32_t* logo_from = nullptr;
  std::vector<SDL_Vertex> verts;
  SDL_BlendMode additive = SDL_BLENDMODE_INVALID;

  Gpu(SDL_Renderer* r, SDL_GPUDevice* d) : ren(r), device(d) {}
  ~Gpu() override {
    if (SDL_getenv("T2KN_GPU_STATS"))
      SDL_Log("t2kn_gpu: warps %llu stores %llu logos %llu blades %llu shots %llu grounds %llu menus %llu",
              (unsigned long long)g_stats.warps, (unsigned long long)g_stats.stores, (unsigned long long)g_stats.logos,
              (unsigned long long)g_stats.blades, (unsigned long long)g_stats.shots, (unsigned long long)g_stats.grounds,
              (unsigned long long)g_stats.menus),
      SDL_Log("t2kn_gpu: pages %llu clones %llu draws %llu begins %llu texts %llu erases %llu reads %llu downloads %llu scans %llu",
              (unsigned long long)g_stats.pages, (unsigned long long)g_stats.clones, (unsigned long long)g_stats.draws, (unsigned long long)g_stats.begins,
              (unsigned long long)g_stats.texts, (unsigned long long)g_stats.erases, (unsigned long long)g_stats.reads,
              (unsigned long long)g_stats.downloads, (unsigned long long)g_stats.scans);
    for (auto& [key, state] : scan_states) SDL_DestroyGPURenderState(state);
    for (SDL_GPURenderState* state : warm_states) SDL_DestroyGPURenderState(state);
    for (auto& [key, state] : feedback_states) SDL_DestroyGPURenderState(state);
    if (feedback_shader) SDL_ReleaseGPUShader(device, feedback_shader);
    for (SDL_Texture* t : {fb_upload[0], fb_upload[1], logo, ground_art, menu_art, menu_lines, smooth})
      if (t) SDL_DestroyTexture(t);
    for (auto& [v, t] : shots) SDL_DestroyTexture(t);
    for (SDL_GPURenderState* s : {blade_state, ground_state, menu_state})
      if (s) SDL_DestroyGPURenderState(s);
    for (SDL_GPUShader* s : {blade_shader, ground_shader, menu_shader})
      if (s) SDL_ReleaseGPUShader(device, s);
    if (glow) SDL_DestroyGPURenderState(glow);
    if (scan_shader) SDL_ReleaseGPUShader(device, scan_shader);
    if (glow_shader) SDL_ReleaseGPUShader(device, glow_shader);
    if (point) SDL_ReleaseGPUSampler(device, point);
    for (auto& [s, t] : free_pages) SDL_DestroyTexture(t);
    for (auto& [w, ring] : maps)
      for (auto& m : ring)
        if (m.tex) SDL_DestroyTexture(m.tex);
    for (SDL_Texture* t : {white, blank, ink})
      if (t) SDL_DestroyTexture(t);
    for (SDL_Texture* t : soft)
      if (t) SDL_DestroyTexture(t);
  }

  bool Init() {
    SDL_GPUShaderCreateInfo info{};
    if (!gpushader::Fill(device, GPU_SHADER(t2kn_glow), info)) return false;
    info.num_samplers = 1;
    glow_shader = SDL_CreateGPUShader(device, &info);
    if (!glow_shader) return false;
    SDL_GPURenderStateCreateInfo state{};
    state.fragment_shader = glow_shader;
    glow = SDL_CreateGPURenderState(ren, &state);
    if (!glow) return false;
    SDL_GPUShaderCreateInfo scan{};
    if (!gpushader::Fill(device, GPU_SHADER(t2kn_scan), scan)) return false;
    scan.num_samplers = 10;
    scan.num_uniform_buffers = 1;
    scan_shader = SDL_CreateGPUShader(device, &scan);
    if (!scan_shader) return false;
    SDL_GPUShaderCreateInfo fb{};
    if (!gpushader::Fill(device, GPU_SHADER(t2kn_feedback), fb)) return false;
    fb.num_samplers = 2;
    fb.num_uniform_buffers = 1;
    feedback_shader = SDL_CreateGPUShader(device, &fb);
    if (!feedback_shader) return false;
    auto make = [&](const gpushader::Code& code, int samplers, SDL_GPUShader*& shader) {
      SDL_GPUShaderCreateInfo i{};
      if (!gpushader::Fill(device, code, i)) return false;
      i.num_samplers = Uint32(samplers);
      i.num_uniform_buffers = 1;
      return (shader = SDL_CreateGPUShader(device, &i)) != nullptr;
    };
    if (!make(GPU_SHADER(t2kn_blade), 1, blade_shader) || !make(GPU_SHADER(t2kn_ground), 1, ground_shader) ||
        !make(GPU_SHADER(t2kn_menu), 2, menu_shader))
      return false;
    for (auto [shader, state] : {std::pair{blade_shader, &blade_state}, std::pair{ground_shader, &ground_state}}) {
      SDL_GPURenderStateCreateInfo info{};
      info.fragment_shader = shader;
      if (!(*state = SDL_CreateGPURenderState(ren, &info))) return false;
    }
    SDL_GPUSamplerCreateInfo s{};
    s.min_filter = s.mag_filter = SDL_GPU_FILTER_NEAREST;
    s.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    s.address_mode_u = s.address_mode_v = s.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    point = SDL_CreateGPUSampler(device, &s);
    if (!point) return false;
    const uint32_t one = 0xffffffffu, none = 0;
    white = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 1, 1);
    blank = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 1, 1);
    if (!white || !blank) return false;
    SDL_UpdateTexture(white, nullptr, &one, 4);
    SDL_UpdateTexture(blank, nullptr, &none, 4);
    SDL_SetTextureScaleMode(white, SDL_SCALEMODE_NEAREST);
    // our dot shapes (remaster.cpp DrawDots)
    constexpr int kN = 64;
    std::vector<uint32_t> px(kN * kN);
    for (int t = 0; t < int(soft.size()); ++t) {
      const float solid = t == 0 ? 0.f : 0.3f + 0.6f * float(t - 1) / float(soft.size() - 2);
      for (int y = 0; y < kN; ++y)
        for (int x = 0; x < kN; ++x) {
          const float dx = (x + 0.5f) / kN * 2 - 1, dy = (y + 0.5f) / kN * 2 - 1, d = std::sqrt(dx * dx + dy * dy);
          const float al = std::clamp(t == 0 ? 1 - d : (1 - d) / (1 - solid), 0.f, 1.f);
          px[size_t(y) * kN + x] = uint32_t(al * 255.f + 0.5f) << 24 | 0xFFFFFFu;
        }
      soft[t] = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, kN, kN);
      if (!soft[t]) return false;
      SDL_UpdateTexture(soft[t], nullptr, px.data(), kN * 4);
      SDL_SetTextureScaleMode(soft[t], SDL_SCALEMODE_LINEAR);
      SDL_SetTextureBlendMode(soft[t], SDL_BLENDMODE_BLEND);
    }
    additive = SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD,
                                          SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
    if (!std::getenv("T2KN_NO_WARMUP")) WarmPipelines();
    return true;
  }

  // The driver builds a pipeline the first time a shader is drawn with a blend mode into a kind of target: a few
  // milliseconds each, mid-picture, the first time an effect shows (a powerup, a big message). One tiny draw of
  // every shader we use with every blend mode, into a page-like texture and the window, builds them all now.
  void WarmPipelines() {
    SDL_Texture* to = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 8, 8);
    SDL_Texture* xrgb = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STATIC, 1, 1);
    SDL_Texture* abgr = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, 1, 1);
    // our custom shaders, each with its bindings pointing at the blank texture
    std::vector<SDL_GPURenderState*> states = {glow, blade_state, ground_state};
    auto make = [&](SDL_GPUShader* shader, int bindings) {
      std::array<SDL_GPUTextureSamplerBinding, 9> bind{};
      for (int i = 0; i < bindings; ++i) bind[size_t(i)] = {GpuTexture(blank), point};
      SDL_GPURenderStateCreateInfo info{};
      info.fragment_shader = shader;
      info.num_sampler_bindings = bindings;
      info.sampler_bindings = bind.data();
      if (SDL_GPURenderState* st = SDL_CreateGPURenderState(ren, &info)) states.push_back(st), warm_states.push_back(st);
    };
    make(scan_shader, 9);
    make(feedback_shader, 1);
    make(menu_shader, 1);
    const uint8_t zeros[256] = {};
    for (SDL_GPURenderState* st : states) SDL_SetGPURenderStateFragmentUniforms(st, 0, zeros, sizeof zeros);
    const SDL_BlendMode blends[] = {SDL_BLENDMODE_NONE, SDL_BLENDMODE_BLEND, SDL_BLENDMODE_BLEND_PREMULTIPLIED,
                                    SDL_BLENDMODE_ADD, SDL_BLENDMODE_ADD_PREMULTIPLIED, SDL_BLENDMODE_MOD,
                                    SDL_BLENDMODE_MUL, additive};
    const SDL_FColor c{0, 0, 0, 0};
    const SDL_Vertex quad[4] = {{{0, 0}, c, {0, 0}}, {{1, 0}, c, {1, 0}}, {{0, 1}, c, {0, 1}}, {{1, 1}, c, {1, 1}}};
    const int index[6] = {0, 1, 2, 2, 1, 3};
    const SDL_FRect rect{0, 0, 1, 1};
    SDL_Texture* was = SDL_GetRenderTarget(ren);
    for (SDL_Texture* target : {to, static_cast<SDL_Texture*>(nullptr)}) {
      if (target == to && !to) continue;
      SDL_SetRenderTarget(ren, target);
      for (SDL_BlendMode b : blends) {
        SDL_SetRenderDrawBlendMode(ren, b);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
        SDL_RenderFillRect(ren, &rect);
        SDL_RenderGeometry(ren, nullptr, quad, 4, index, 6);
        for (SDL_Texture* t : {white, xrgb, abgr, soft[0]}) {
          if (!t) continue;
          SDL_BlendMode keep = SDL_BLENDMODE_NONE;
          SDL_GetTextureBlendMode(t, &keep);
          SDL_SetTextureBlendMode(t, b);
          SDL_RenderGeometry(ren, t, quad, 4, index, 6);
          SDL_SetTextureBlendMode(t, keep);
        }
        SDL_BlendMode keep = SDL_BLENDMODE_NONE;
        SDL_GetTextureBlendMode(white, &keep);
        SDL_SetTextureBlendMode(white, b);
        for (SDL_GPURenderState* st : states) {
          SDL_SetGPURenderState(ren, st);
          SDL_RenderGeometry(ren, white, quad, 4, index, 6);
          SDL_SetGPURenderState(ren, nullptr);
        }
        SDL_SetTextureBlendMode(white, keep);
      }
    }
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
    SDL_SetRenderTarget(ren, was);
    SDL_FlushRenderer(ren);
    for (SDL_Texture* t : {to, xrgb, abgr})
      if (t) SDL_DestroyTexture(t);
  }

  // Pages: textures pooled by scale (a page is cloned for every picture drawn).
  SDL_Texture* TakeTexture(unsigned scale) {
    for (size_t i = 0; i < free_pages.size(); ++i)
      if (free_pages[i].first == scale) {
        SDL_Texture* t = free_pages[i].second;
        free_pages.erase(free_pages.begin() + i);
        return t;
      }
    ++g_new_textures;
    SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, int(kWidth * scale),
                                       int(kHeight * scale));
    if (t) SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
    return t;
  }
  void GiveBack(SDL_Texture* t, unsigned scale) {
    if (!t) return;
    // keep plenty of each scale (feedback passes and side pages come and go every picture)
    size_t same = 0;
    for (auto& [s, tex] : free_pages) same += s == scale;
    if (same < 48) free_pages.push_back({scale, t});
    else Destroy(t);
  }
  // Pages come from a pool, so a picture's set of pages is often new: without a limit the scan's states would
  // grow all session. Past 256, the states no scan used in the last 512 go (pictures long since shown).
  void SweepScanStates() {
    if (scan_states.size() < 256) return;
    for (auto it = scan_states.begin(); it != scan_states.end();) {
      auto used = scan_used.find(it->first);
      if (used == scan_used.end() || used->second + 512 < scan_count) {
        if (it->second) SDL_DestroyGPURenderState(it->second);
        if (used != scan_used.end()) scan_used.erase(used);
        it = scan_states.erase(it);
      } else {
        ++it;
      }
    }
  }
  // A texture going: the render states that bind it go too (a new texture may take its address).
  void Destroy(SDL_Texture* t) {
    if (!t) return;
    SDL_GPUTexture* gone = GpuTexture(t);
    for (auto it = scan_states.begin(); it != scan_states.end();)
      if (std::find(it->first.begin(), it->first.end(), gone) != it->first.end())
        SDL_DestroyGPURenderState(it->second), scan_used.erase(it->first), it = scan_states.erase(it);
      else ++it;
    if (auto it = feedback_states.find(gone); it != feedback_states.end())
      SDL_DestroyGPURenderState(it->second), feedback_states.erase(it);
    SDL_DestroyTexture(t);
    ++g_freed[0];
  }
  // A page (and its light layer when layers are on), blank or a copy of another's.
  std::shared_ptr<Page> NewPage(unsigned scale, const Page* copy_of = nullptr) {
    Timed timed(kNew);
    SDL_Texture* t = TakeTexture(scale);
    if (!t) return {};
    SDL_Texture* l = look.light_layer && style == Style::remaster ? TakeTexture(scale) : nullptr;
    ++(copy_of ? g_stats.clones : g_stats.pages);
    auto fill = [&](SDL_Texture* to, SDL_Texture* from) {
      TargetScope target(ren, to);
      if (from) {
        SDL_SetTextureBlendMode(from, SDL_BLENDMODE_NONE);
        SDL_RenderTexture(ren, from, nullptr, nullptr);
      } else {
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
        SDL_RenderClear(ren);
      }
    };
    fill(t, copy_of ? copy_of->tex : nullptr);
    if (l) fill(l, copy_of ? copy_of->light : nullptr);
    return std::make_shared<Page>(*this, t, l, scale);
  }

  // ---- TriangleRasterizer
  std::shared_ptr<RasterPage> create_page(unsigned scale) override { return NewPage(scale); }

  bool draw_page(RasterPage& raw, const PhotonField& f, unsigned scale, float horizontal) override {
    Timed timed(kDraw);
    auto& page = static_cast<Page&>(raw);
    ++g_stats.draws;
    // the style can change mid-game (Enhanced <-> Remaster) while the game keeps its pages: a page gets its light
    // layer (blank) when the layers are on, and gives it back when they are off
    const bool layers = look.light_layer && style == Style::remaster;
    if (layers && !page.light) {
      if ((page.light = TakeTexture(page.scale))) {
        TargetScope clear(ren, page.light);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
        SDL_RenderClear(ren);
      }
    } else if (!layers && page.light) {
      GiveBack(page.light, page.scale);
      page.light = nullptr;
    }
    TargetScope target(ren, page.tex);
    const float bottom = style == Style::remaster ? DrawOurs(f, float(scale), horizontal, page.tex, page.light)
                                                  : DrawField(f, float(scale), horizontal);
    page.bottom = std::max(page.bottom, unsigned(std::clamp(bottom, 0.f, float(kHeight * scale))));
    return true;
  }

  bool nested_layers() const override { return true; }   // t2kn_scan.frag.hlsl walks layered chains

  std::shared_ptr<RasterPicture> scan_pages(const std::array<RasterPage*, 3>& layers,
                                            const std::array<RasterPage*, 6>& sides, std::span<const uint32_t> records,
                                            unsigned w, unsigned h, unsigned scale) override {
    Timed timed(kScan);
    ++g_stats.scans;
    // the map: `w` records a row, two texels a record
    const size_t count = records.size() / 2;
    const int rows = int((count + w - 1) / w);
    const int map_w = int(2 * w);
    ScanMap& slot = maps[map_w][map_turn[map_w]++ % 4];
    if (!slot.tex || slot.h < rows) {
      if (slot.tex) SDL_DestroyTexture(slot.tex), ++g_freed[1];
      slot.h = std::max(rows, int(h));   // (a whole picture's rows: grown once)
      slot.tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, map_w, slot.h);
      if (!slot.tex) return {};
      SDL_SetTextureScaleMode(slot.tex, SDL_SCALEMODE_NEAREST);
      SDL_SetTextureBlendMode(slot.tex, SDL_BLENDMODE_NONE);
    }
    SDL_Texture* map = slot.tex;
    map_rows.assign(size_t(map_w) * rows, 0);
    std::memcpy(map_rows.data(), records.data(), records.size() * 4);
    SDL_Rect area{0, 0, map_w, rows};
    {
      Timed upload(kUpload);
      if (!SDL_UpdateTexture(map, &area, map_rows.data(), map_w * 4)) return {};
    }
    // a render state a set of pages (cached: the pages come from a pool)
    auto state_for = [&](bool light) -> SDL_GPURenderState* {
      auto tex = [&](RasterPage* p) {
        SDL_Texture* t = p ? (light ? static_cast<Page*>(p)->light : static_cast<Page*>(p)->tex) : nullptr;
        return GpuTexture(t ? t : blank);
      };
      std::array<SDL_GPUTexture*, 9> key{};
      for (unsigned i = 0; i < 3; ++i) key[i] = tex(layers[i]);
      for (unsigned i = 0; i < 6; ++i) key[3 + i] = tex(sides[i]);
      scan_used[key] = ++scan_count;
      SDL_GPURenderState*& state = scan_states[key];
      if (!state) {
        SweepScanStates();
        std::array<SDL_GPUTextureSamplerBinding, 9> bind{};
        for (unsigned i = 0; i < 9; ++i) bind[i] = {key[i], point};
        SDL_GPURenderStateCreateInfo info{};
        info.fragment_shader = scan_shader;
        info.num_sampler_bindings = 9;
        info.sampler_bindings = bind.data();
        state = SDL_CreateGPURenderState(ren, &info);
        ++g_new_states;
        if (!state) scan_states.erase(key);
      }
      return state;
    };
    SDL_GPURenderState* state = state_for(false);
    if (!state) return {};
    bool any_light = false;
    for (RasterPage* p : layers) any_light |= p && static_cast<Page*>(p)->light;
    for (RasterPage* p : sides) any_light |= p && static_cast<Page*>(p)->light;
    std::shared_ptr<Picture> pic = TakePicture(w * scale, h * scale);
    if (!pic) return {};
    if (any_light && !pic->light &&
        !(pic->light = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, int(w * scale), int(h * scale))))
      any_light = false;
    auto pass = [&](SDL_GPURenderState* s, SDL_Texture* to, uint32_t light) {
      const uint32_t info[8] = {scale, w, w * scale, h * scale, light, 0, 0, 0};
      SDL_SetGPURenderStateFragmentUniforms(s, 0, info, sizeof info);
      TargetScope target(ren, to);
      SDL_SetGPURenderState(ren, s);
      const float W = float(w * scale), H = float(h * scale);
      const SDL_FColor c{1, 1, 1, 1};
      const SDL_Vertex quad[4] = {{{0, 0}, c, {0, 0}}, {{W, 0}, c, {1, 0}}, {{0, H}, c, {0, 1}}, {{W, H}, c, {1, 1}}};
      const int index[6] = {0, 1, 2, 2, 1, 3};
      SDL_RenderGeometry(ren, map, quad, 4, index, 6);
      SDL_SetGPURenderState(ren, nullptr);
    };
    pass(state, pic->tex, 0);
    pic->has_light = false;
    if (any_light)
      if (SDL_GPURenderState* ls = state_for(true)) pass(ls, pic->light, 1), pic->has_light = true;
    return pic;
  }

  // A picture from the pool (one nobody holds any more), sized w x h pixels.
  std::shared_ptr<Picture> TakePicture(unsigned w, unsigned h) {
    // a free one of this size (pictures of two sizes alternate on the title - the feedback's and the screen's:
    // remaking textures the GPU may still be reading made the CPU wait); a new one when none fits (a free one of
    // another size is remade only when the pool is large)
    std::shared_ptr<Picture> pic, other;
    for (auto& p : pictures)
      if (p.use_count() == 1) {
        if (p->tex && p->width == w && p->height == h) { pic = p; break; }
        if (!other) other = p;
      }
    if (!pic && other && pictures.size() >= 16) pic = other;
    if (!pic) pictures.push_back(pic = std::make_shared<Picture>());
    pic->ren = ren;
    pic->has_light = false;
    if (!pic->tex || pic->width != w || pic->height != h) {
      for (SDL_Texture** t : {&pic->tex, &pic->light})
        if (*t) Destroy(*t), *t = nullptr;
      pic->tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, int(w), int(h));
      if (!pic->tex) return {};
      SDL_SetTextureScaleMode(pic->tex, SDL_SCALEMODE_NEAREST);
      pic->width = w, pic->height = h;
    }
    return pic;
  }

  // A feedback result back into a page (the area from source_x, w x h pixels), on the GPU.
  bool store_page(RasterPage& raw, const RasterPicture& from, unsigned w, unsigned h, unsigned source_x) override {
    Timed timed(kStore);
    auto* pic = dynamic_cast<const Picture*>(&from);
    if (!pic || !pic->tex) return false;
    auto& page = static_cast<Page&>(raw);
    ++g_stats.stores;
    const SDL_FRect src{float(source_x), 0, float(w), float(h)}, dst{0, 0, float(w), float(h)};
    {
      TargetScope target(ren, page.tex);
      SDL_SetTextureBlendMode(pic->tex, SDL_BLENDMODE_NONE);
      SDL_RenderTexture(ren, pic->tex, &src, &dst);
    }
    if (page.light) {   // the warped picture is history, not light (the CRT++ trails do their own)
      TargetScope target(ren, page.light);
      SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
      SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
      SDL_RenderFillRect(ren, &dst);
    }
    page.bottom = std::max(page.bottom, h);
    return true;
  }

  // ---- FeedbackShader (his app/feedback_gpu.h on this renderer)
  SDL_Texture* Bring(const FrameImage& f, SDL_Texture*& upload) {
    if (f.gpu) {
      auto* pic = dynamic_cast<const Picture*>(f.gpu.get());
      return pic ? pic->tex : nullptr;
    }
    if (f.rgb.size() < size_t(f.width) * f.height || !f.width) return nullptr;
    float w = 0, h = 0;
    if (upload) SDL_GetTextureSize(upload, &w, &h);
    if (!upload || w != f.width || h != f.height) {
      if (upload) SDL_DestroyTexture(upload), ++g_freed[2];
      upload = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, int(f.width), int(f.height));
      if (!upload) return nullptr;
      SDL_SetTextureScaleMode(upload, SDL_SCALEMODE_NEAREST);
    }
    SDL_UpdateTexture(upload, nullptr, f.rgb.data(), int(f.width * 4));
    return upload;
  }
  bool begin(const FrameImage& source, const FrameImage& prior) override {
    if (source.width != prior.width || source.height != prior.height) return false;
    fb_source = source, fb_prior = prior;   // (held: the pool must not hand them out as results meanwhile)
    return Bring(fb_source, fb_upload[0]) && Bring(fb_prior, fb_upload[1]);
  }
  bool evaluate(FeedbackMap m, unsigned scale, FrameImage& image) override {
    Timed timed(kFeedback);
    SDL_Texture* history = Bring(fb_source, fb_upload[0]);
    SDL_Texture* prior = fb_prior.gpu ? Bring(fb_prior, fb_upload[1]) : fb_upload[1];
    if (!history || !prior) return false;
    SDL_GPUTexture* key = GpuTexture(prior);
    SDL_GPURenderState*& state = feedback_states[key];
    if (!state) {
      const SDL_GPUTextureSamplerBinding bind{key, point};
      SDL_GPURenderStateCreateInfo info{};
      info.fragment_shader = feedback_shader;
      info.num_sampler_bindings = 1;
      info.sampler_bindings = &bind;
      state = SDL_CreateGPURenderState(ren, &info);
      ++g_new_states;
      if (!state) {
        feedback_states.erase(key);
        return false;
      }
    }
    const unsigned w = fb_source.width, h = fb_source.height;
    auto pic = TakePicture(w, h);
    if (!pic) return false;
    ++g_stats.warps;
    // his Params: one attenuation a published title pass (a fractional preview keeps its strength)
    struct Params { float a, b, x, y; uint32_t w, h; float fade; uint32_t cell_scale; int32_t origin[2], column[2], row[2]; float phase, pad; };
    const double fade = m.cartridge_cells ? m.fade * m.phase : m.fade;
    const Params p{float(m.real), float(m.imag), float(m.x * scale), float(m.y * scale), w, h, float(fade),
                   m.cartridge_cells ? scale : 0u, {int32_t(m.x * 65536), int32_t(m.y * 65536)},
                   {int32_t(m.real * 65536), int32_t(m.imag * 65536)}, {m.row_x, m.row_y}, float(m.phase), 0};
    SDL_SetGPURenderStateFragmentUniforms(state, 0, &p, sizeof p);
    {
      TargetScope target(ren, pic->tex);
      SDL_SetTextureBlendMode(history, SDL_BLENDMODE_NONE);
      SDL_SetGPURenderState(ren, state);
      const float W = float(w), H = float(h);
      const SDL_FColor c{1, 1, 1, 1};
      const SDL_Vertex quad[4] = {{{0, 0}, c, {0, 0}}, {{W, 0}, c, {1, 0}}, {{0, H}, c, {0, 1}}, {{W, H}, c, {1, 1}}};
      const int index[6] = {0, 1, 2, 2, 1, 3};
      SDL_RenderGeometry(ren, history, quad, 4, index, 6);
      SDL_SetGPURenderState(ren, nullptr);
    }
    image.width = w, image.height = h;
    image.rgb.clear();
    image.gpu = pic;
    return true;
  }
  // The title logo over a warped picture: bilinear, its empty texels see-through (premultiplied, as his CPU blend).
  bool paint_logo(FrameImage& image, std::span<const uint32_t> art, unsigned w, unsigned h, double left, double top,
                  double dx, double dy) override {
    auto* pic = dynamic_cast<Picture*>(image.gpu.get());
    if (!pic || !pic->tex || dx <= 0 || dy <= 0 || art.size() < size_t(w) * h) return false;
    if (!logo || logo_from != art.data()) {
      if (logo) SDL_DestroyTexture(logo), ++g_freed[3];
      logo = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, int(w), int(h));
      if (!logo) return false;
      SDL_UpdateTexture(logo, nullptr, art.data(), int(w * 4));   // (0 or opaque: already premultiplied)
      SDL_SetTextureScaleMode(logo, SDL_SCALEMODE_LINEAR);
      SDL_SetTextureBlendMode(logo, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
      logo_from = art.data();
    }
    ++g_stats.logos;
    TargetScope target(ren, pic->tex);
    const SDL_FRect dst{float(left), float(top), float(w * dx), float(h * dy)};
    SDL_RenderTexture(ren, logo, nullptr, &dst);
    return true;
  }

  // A quad over `area` (page pixels) whose uv are the page pixel coordinates (his shaders' SV_Position).
  void PixelQuad(SDL_Texture* tex, const SDL_FRect& area) {
    const SDL_FColor c{1, 1, 1, 1};
    const float x0 = area.x, y0 = area.y, x1 = area.x + area.w, y1 = area.y + area.h;
    const SDL_Vertex quad[4] = {{{x0, y0}, c, {x0, y0}}, {{x1, y0}, c, {x1, y0}}, {{x0, y1}, c, {x0, y1}}, {{x1, y1}, c, {x1, y1}}};
    const int index[6] = {0, 1, 2, 2, 1, 3};
    SDL_RenderGeometry(ren, tex, quad, 4, index, 6);
  }
  // A whole-picture quad with uv 0..1.
  void FullQuad(SDL_Texture* tex, float w, float h) {
    const SDL_FColor c{1, 1, 1, 1};
    const SDL_Vertex quad[4] = {{{0, 0}, c, {0, 0}}, {{w, 0}, c, {1, 0}}, {{0, h}, c, {0, 1}}, {{w, h}, c, {1, 1}}};
    const int index[6] = {0, 1, 2, 2, 1, 3};
    SDL_RenderGeometry(ren, tex, quad, 4, index, 6);
  }

  // The heated claw blade (his draw_blade): over the blade's box, premultiplied.
  bool draw_blade(RasterPage& raw, const HeatedBlade& blade) override {
    Timed timed(kSpecial);
    auto& page = static_cast<Page&>(raw);
    struct Params { float points[6][4], hues[2][4], heat[4]; } p{};
    float left = 384, top = 280, right = 0, bottom = 0;
    for (unsigned f = 0; f < 2; ++f) {
      const auto& face = blade.faces[f];
      const auto hue = decode_jaguar_colour(uint16_t(face.chroma * 256 + 255));
      p.hues[f][0] = hue.red / 255.f, p.hues[f][1] = hue.green / 255.f, p.hues[f][2] = hue.blue / 255.f;
      for (unsigned i = 0; i < 3; ++i) {
        const auto& v = face.points[i];
        float* point = p.points[f * 3 + i];
        point[0] = v.x, point[1] = v.y, point[2] = v.shade / 255.f;
        left = std::min(left, v.x), right = std::max(right, v.x), top = std::min(top, v.y), bottom = std::max(bottom, v.y);
      }
    }
    p.heat[0] = blade.lag_x, p.heat[1] = blade.lag_y, p.heat[2] = blade.radius, p.heat[3] = float(page.scale);
    const float margin = 1 + 3 * (blade.radius + std::hypot(blade.lag_x, blade.lag_y));
    left = std::clamp(std::floor(left - margin), 0.f, 384.f), right = std::clamp(std::ceil(right + margin), 0.f, 384.f);
    top = std::clamp(std::floor(top - margin), 0.f, 280.f), bottom = std::clamp(std::ceil(bottom + margin), 0.f, 280.f);
    if (right <= left || bottom <= top) return true;
    ++g_stats.blades;
    const float s = float(page.scale);
    SDL_SetGPURenderStateFragmentUniforms(blade_state, 0, &p, sizeof p);
    TargetScope target(ren, page.tex);
    SDL_SetTextureBlendMode(white, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
    SDL_SetGPURenderState(ren, blade_state);
    PixelQuad(white, {left * s, top * s, (right - left) * s, (bottom - top) * s});
    SDL_SetGPURenderState(ren, nullptr);
    page.bottom = std::max(page.bottom, unsigned(bottom) * page.scale);
    return true;
  }

  // An enemy shot (his draw_shot): its 16 x 16 art with a soft halo of its own colours, drawn smooth, premultiplied.
  bool draw_shot(RasterPage& raw, std::span<const uint8_t> art, unsigned variant, float cx, float cy, float spacing) override {
    Timed timed(kSpecial);
    constexpr int side = 26, pad = 5;
    if (variant >= 2 || art.size() < size_t(2 * (320 * 15 + 16))) return false;
    SDL_Texture*& texture = shots[variant];
    if (!texture) {
      std::array<uint32_t, side * side> pixels{};
      std::array<std::array<float, 3>, side * side> halo{};
      for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) {
          const auto pos = 2 * (320 * y + x);
          const uint16_t cry = uint16_t(art[pos] * 256 + art[pos + 1]);
          if (!cry) continue;
          const auto c = decode_jaguar_colour(cry);
          pixels[(pad + y) * side + pad + x] = 0xff000000u | (c.blue << 16) | (c.green << 8) | c.red;
          for (int j = -pad; j <= pad; ++j)
            for (int i = -pad; i <= pad; ++i) {
              const float light = .025f * std::exp(-(i * i + j * j) / 8.f);
              auto& glow = halo[(pad + y + j) * side + pad + x + i];
              glow[0] += light * c.red, glow[1] += light * c.green, glow[2] += light * c.blue;
            }
        }
      for (size_t i = 0; i < pixels.size(); ++i)
        if (!pixels[i]) {
          const auto& c = halo[i];
          const auto r = unsigned(std::lround(c[0])), g = unsigned(std::lround(c[1])), b = unsigned(std::lround(c[2]));
          pixels[i] = r | (g << 8) | (b << 16) | (std::max({r, g, b}) << 24);
        }
      texture = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, side, side);
      if (!texture) return false;
      SDL_UpdateTexture(texture, nullptr, pixels.data(), side * 4);
      SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
      SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
    }
    ++g_stats.shots;
    auto& page = static_cast<Page&>(raw);
    const float s = float(page.scale), size = side * spacing, left = cx + .5f - size / 2, top = cy + .5f - size / 2;
    TargetScope target(ren, page.tex);
    const SDL_FRect dst{left * s, top * s, size * s, size * s};
    SDL_RenderTexture(ren, texture, nullptr, &dst);
    page.bottom = std::max(page.bottom, unsigned(std::clamp(std::ceil(top + size), 0.f, 280.f)) * page.scale);
    return true;
  }

  // The bonus rounds' ground plane (his ground_plane): 128 rows of the art through the game's row mapping.
  bool ground_plane(RasterPage& raw, std::span<const uint8_t> art, std::span<const GroundRow> rows, unsigned scale,
                    unsigned height, bool from_top) override {
    Timed timed(kSpecial);
    if (art.size() < 640 * 129) return false;
    if (art.data() != ground_from || !ground_art) {
      if (!ground_art) {
        ground_art = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 320, 129);
        if (!ground_art) return false;
        SDL_SetTextureScaleMode(ground_art, SDL_SCALEMODE_NEAREST);
        SDL_SetTextureBlendMode(ground_art, SDL_BLENDMODE_NONE);
      }
      std::vector<uint32_t> texels(320 * 129);   // red = the first byte, green = the second
      for (size_t i = 0; i < texels.size(); ++i) texels[i] = 0xff000000u | uint32_t(art[2 * i]) << 16 | uint32_t(art[2 * i + 1]) << 8;
      SDL_UpdateTexture(ground_art, nullptr, texels.data(), 320 * 4);
      ground_from = art.data();
    }
    struct Params { std::array<GroundRow, 128> rows; uint32_t scale, height, top, pad; std::array<uint32_t, 256> hues; };
    static const auto hues = [] {
      std::array<uint32_t, 256> result{};
      for (unsigned i = 0; i < 256; ++i) {
        const auto c = decode_jaguar_colour(uint16_t(i * 256 + 255));
        result[i] = (c.red << 16) | (c.green << 8) | c.blue;
      }
      return result;
    }();
    static_assert(sizeof(GroundRow) == 16);
    ++g_stats.grounds;
    Params p{{}, scale, height, uint32_t(from_top), 0, hues};
    std::copy_n(rows.begin(), std::min<size_t>(rows.size(), 128), p.rows.begin());
    auto& page = static_cast<Page&>(raw);
    SDL_SetGPURenderStateFragmentUniforms(ground_state, 0, &p, sizeof p);
    TargetScope target(ren, page.tex);
    SDL_SetGPURenderState(ren, ground_state);
    PixelQuad(ground_art, {0, float((from_top ? 0 : height - 128) * scale), float(384 * scale), float(128 * scale)});
    SDL_SetGPURenderState(ren, nullptr);
    page.bottom = std::max(page.bottom, (from_top ? 128 : height) * scale);
    return true;
  }

  // The menu's wave (his menu_warp): each output line along its own line through the 320 x 240 menu picture.
  bool menu_warp(const FrameImage& texture, const FrameImage& lines, unsigned scale, FrameImage& image, int origin) override {
    Timed timed(kSpecial);
    if (texture.width != 320 || texture.height != 240 || texture.rgb.size() < 320 * 240 || lines.width != 3 ||
        lines.rgb.size() < size_t(3) * lines.height)
      return false;
    if (!menu_art) {
      menu_art = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, 320, 240);
      if (!menu_art) return false;
      SDL_SetTextureScaleMode(menu_art, SDL_SCALEMODE_NEAREST);
      SDL_SetTextureBlendMode(menu_art, SDL_BLENDMODE_NONE);
    }
    SDL_UpdateTexture(menu_art, nullptr, texture.rgb.data(), 320 * 4);
    if (!menu_lines || menu_lines_h != int(lines.height)) {
      if (menu_state) SDL_DestroyGPURenderState(menu_state), menu_state = nullptr;
      if (menu_lines) SDL_DestroyTexture(menu_lines);
      menu_lines = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 3, int(lines.height));
      if (!menu_lines) return false;
      menu_lines_h = int(lines.height);
      const SDL_GPUTextureSamplerBinding bind{GpuTexture(menu_lines), point};
      SDL_GPURenderStateCreateInfo info{};
      info.fragment_shader = menu_shader;
      info.num_sampler_bindings = 1;
      info.sampler_bindings = &bind;
      if (!(menu_state = SDL_CreateGPURenderState(ren, &info))) return false;
    }
    SDL_UpdateTexture(menu_lines, nullptr, lines.rgb.data(), 3 * 4);
    ++g_stats.menus;   // (the floats' bits, as they are)
    const unsigned w = 384 * scale, h = lines.height;
    auto pic = TakePicture(w, h);
    if (!pic) return false;
    const uint32_t params[8] = {w, h, scale, 240, uint32_t(origin), 0, 0, 0};
    SDL_SetGPURenderStateFragmentUniforms(menu_state, 0, params, sizeof params);
    {
      TargetScope target(ren, pic->tex);
      SDL_SetGPURenderState(ren, menu_state);
      FullQuad(menu_art, float(w), float(h));
      SDL_SetGPURenderState(ren, nullptr);
    }
    image.width = w, image.height = h;
    image.rgb.clear();
    image.gpu = pic;
    return true;
  }

  // CPU tiles: not offered (his CPU path draws them).
  bool rasterize(std::span<const WebTriangle>, unsigned, TriangleTile&) override { return false; }

  // ---- Style::remaster: our renderer's look (remaster.cpp: DrawDots, DrawTris, DrawLineList, GlowDisc ...), by role.
  // Our order: stars (soft cones), the web's panels, lines (feathered), solids, enemy bullet halos, lightning (glow
  // + hot core), particles (solid discs, soft rim) with the power-ups' halos. Page pixels: `scale` a cell; `horizontal`
  // = the cell's display width over its height, so round things are drawn wider by it to look round.
  static SDL_FColor Cry(unsigned chroma, float shade) {
    const auto c = decode_jaguar_colour(uint16_t((chroma << 8) | unsigned(std::clamp(shade, 0.f, 255.f) + .5f)));
    return {c.red / 255.f, c.green / 255.f, c.blue / 255.f, 1};
  }
  struct Ours {
    Gpu& g;
    float scale, horizontal;
    SDL_Texture* page;
    SDL_Texture* light;   // the light layer, or null
    float lowest = 0;
    std::vector<SDL_Vertex> v;
    float X(float x) const { return (x + .5f) * scale; }
    float Y(float y) const { return (y + .5f) * scale; }
    void Put(float x, float y, SDL_FColor c, float u = 0, float w = 0) {
      v.push_back({{x, y}, c, {u, w}});
      lowest = std::max(lowest, y);
    }
    // Draws what's gathered into the page, and also into the light layer when `lit` (a kind that gives light).
    void Flush(SDL_BlendMode mode, SDL_Texture* tex = nullptr, bool lit = false) {
      if (v.empty()) return;
      if (tex) SDL_SetTextureBlendMode(tex, mode);
      else SDL_SetRenderDrawBlendMode(g.ren, mode);
      SDL_RenderGeometry(g.ren, tex, v.data(), int(v.size()), nullptr, 0);
      if (lit && light) {
        SDL_SetRenderTarget(g.ren, light);
        SDL_RenderGeometry(g.ren, tex, v.data(), int(v.size()), nullptr, 0);
        SDL_SetRenderTarget(g.ren, page);
      }
      v.clear();
    }
    // A line: a solid core `core` page px each side of the centre, a `feather` px fade each side (DrawLineList),
    // ends extended by the core so joined segments meet. Additive lines fade by colour (premultiplied).
    void Line(float x0, float y0, float x1, float y1, SDL_FColor c0, SDL_FColor c1, float core, float feather, float alpha,
              bool add, float whiten = 0) {
      x0 = X(x0) / horizontal, y0 = Y(y0), x1 = X(x1) / horizontal, y1 = Y(y1);   // in round space
      const float dx = x1 - x0, dy = y1 - y0, len = std::sqrt(dx * dx + dy * dy);
      if (len < 0.01f) return;
      auto col = [&](SDL_FColor c, float a) {
        auto ch = [&](float x) { return x + (1 - x) * whiten; };
        c = {ch(c.r), ch(c.g), ch(c.b), a * alpha};
        return add ? SDL_FColor{c.r * c.a, c.g * c.a, c.b * c.a, 1} : c;
      };
      const float ux = -dy / len, uy = dx / len, ex = dx / len * core, ey = dy / len * core, o = core + feather;
      x0 -= ex, y0 -= ey, x1 += ex, y1 += ey;
      const SDL_FColor a_in = col(c0, 1), a_out = col(c0, 0), b_in = col(c1, 1), b_out = col(c1, 0);
      const float offs[4] = {o, core, -core, -o};
      const SDL_FColor ac[4] = {a_out, a_in, a_in, a_out}, bc[4] = {b_out, b_in, b_in, b_out};
      for (int k = 0; k < 3; ++k) {
        const float p = offs[k], q = offs[k + 1];
        auto A = [&](float d, SDL_FColor c) { Put((x0 + ux * d) * horizontal, y0 + uy * d, c); };
        auto B = [&](float d, SDL_FColor c) { Put((x1 + ux * d) * horizontal, y1 + uy * d, c); };
        A(p, ac[k]), A(q, ac[k + 1]), B(p, bc[k]);
        A(q, ac[k + 1]), B(q, bc[k + 1]), B(p, bc[k]);
      }
    }
    // A textured dot (our soft shapes), radius r page px.
    void Dot(float x, float y, float r, SDL_FColor c) {
      const float cx = X(x), cy = Y(y), rx = r * horizontal;
      Put(cx - rx, cy - r, c, 0, 0), Put(cx + rx, cy - r, c, 1, 0), Put(cx - rx, cy + r, c, 0, 1);
      Put(cx + rx, cy - r, c, 1, 0), Put(cx + rx, cy + r, c, 1, 1), Put(cx - rx, cy + r, c, 0, 1);
    }
    // An additive radial glow (GlowDisc): colour x a at the centre, 45% at 0.4 of the radius, 0 at the rim.
    void Glow(float x, float y, float r, SDL_FColor c, float a) {
      constexpr int kSeg = 20;
      const float cx = X(x), cy = Y(y), rm = r * .4f;
      const SDL_FColor in{c.r * a, c.g * a, c.b * a, 1}, mid{in.r * .45f, in.g * .45f, in.b * .45f, 1}, out{0, 0, 0, 1};
      for (int k = 0; k < kSeg; ++k) {
        const float a0 = k * 2 * float(M_PI) / kSeg, a1 = (k + 1) * 2 * float(M_PI) / kSeg;
        const float c0 = std::cos(a0) * horizontal, s0 = std::sin(a0), c1 = std::cos(a1) * horizontal, s1 = std::sin(a1);
        Put(cx, cy, in), Put(cx + c0 * rm, cy + s0 * rm, mid), Put(cx + c1 * rm, cy + s1 * rm, mid);
        Put(cx + c0 * rm, cy + s0 * rm, mid), Put(cx + c0 * r, cy + s0 * r, out), Put(cx + c1 * rm, cy + s1 * rm, mid);
        Put(cx + c1 * rm, cy + s1 * rm, mid), Put(cx + c0 * r, cy + s0 * r, out), Put(cx + c1 * r, cy + s1 * r, out);
      }
    }
    SDL_FColor Colour(const WebTriangle& t, unsigned i) const {
      return Cry(t.multicolour ? t.vertex_chroma[i] : t.chroma, t.points[i].shade);
    }
    void Triangle(const WebTriangle& t) {
      for (unsigned i = 0; i < 3; ++i) Put(X(t.points[i].x), Y(t.points[i].y), Colour(t, i));
    }
    // FattenShot: a band `r` cells wide each side of every edge (ends extended by r), like a stroked polygon, so
    // the bullets' hair-thin slivers read as the solid blobs the Jaguar's coarse pixels made of them.
    void Fatten(const WebTriangle& t, float r) {
      for (unsigned k = 0; k < 3; ++k) {
        const unsigned j = (k + 1) % 3;
        const auto &a = t.points[k], &b = t.points[j];
        float dx = (b.x - a.x) / horizontal, dy = b.y - a.y;   // round space
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len < 1e-4f) continue;
        dx /= len, dy /= len;
        const float nx = -dy * r * horizontal, ny = dx * r, ex = dx * r * horizontal, ey = dy * r;
        const float ax = a.x - ex, ay = a.y - ey, bx = b.x + ex, by = b.y + ey;
        const SDL_FColor ca = Colour(t, k), cb = Colour(t, j);
        Put(X(ax + nx), Y(ay + ny), ca), Put(X(bx + nx), Y(by + ny), cb), Put(X(bx - nx), Y(by - ny), cb);
        Put(X(ax + nx), Y(ay + ny), ca), Put(X(bx - nx), Y(by - ny), cb), Put(X(ax - nx), Y(ay - ny), ca);
      }
    }
  };

  float DrawOurs(const PhotonField& f, float scale, float horizontal, SDL_Texture* page, SDL_Texture* light) {
    Ours o{*this, scale, horizontal, page, light};
    const Look& k = look;
    auto is_dot = [](DrawRole r) { return r != DrawRole::starfield && r != DrawRole::other && r != DrawRole::sprite; };
    // stars: a soft cone, full colour in the middle
    for (const auto& p : f.stars)
      if (!is_dot(p.role) && p.role != DrawRole::sprite)
        o.Dot(p.x, p.y, std::max(1.2f, scale * .7f * p.weight), Cry(p.colour >> 8, float(p.colour & 255)));
    o.Flush(SDL_BLENDMODE_BLEND, soft[0], true);
    // the web's panels
    for (const auto& t : f.web.triangles)
      if (t.role == DrawRole::web) o.Triangle(t);
    o.Flush(SDL_BLENDMODE_NONE);
    // lines: the web and wireframes (the game's thin vectors 0.6 of the width)
    for (const auto& b : f.web.beams) {
      if (b.role == DrawRole::bolt) continue;
      const float core = std::max(.5f, k.line_width * (b.weight >= 1.5f ? 1.f : .6f) * scale * .5f - .5f);
      o.Line(b.first.x, b.first.y, b.last.x, b.last.y, Cry(b.chroma, b.first.shade), Cry(b.chroma, b.last.shade), core, 1, 1, false);
    }
    o.Flush(SDL_BLENDMODE_BLEND, nullptr, true);
    // solids: enemies, the claw, bullets (grown so they read)
    for (const auto& t : f.web.triangles)
      if (t.role != DrawRole::web) {
        o.Triangle(t);
        if (t.role == DrawRole::enemy_shot && k.shot_size > 0) o.Fatten(t, k.shot_size);
      }
    o.Flush(SDL_BLENDMODE_NONE);
    // enemy bullet halos (AddShotGlow, DrawShotGlows): a bullet = its slivers' triangles in a row, close together; its halo is
    // centred on it, sized by its extent, in its brightest colour lifted to full (a far bullet still shows), plus
    // a tight hot core
    if (k.shot_glow > 0) {
      const float g = k.shot_glow;
      const auto& tris = f.web.triangles;
      for (size_t i = 0; i < tris.size();) {
        if (tris[i].role != DrawRole::enemy_shot) { ++i; continue; }
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        SDL_FColor best{0, 0, 0, 1};
        float most = 0;
        size_t j = i;
        for (; j < tris.size() && tris[j].role == DrawRole::enemy_shot; ++j) {
          float a0 = 1e9f, b0 = 1e9f, a1 = -1e9f, b1 = -1e9f;
          for (auto& p : tris[j].points) a0 = std::min(a0, p.x), a1 = std::max(a1, p.x), b0 = std::min(b0, p.y), b1 = std::max(b1, p.y);
          if (j > i && (a0 > x1 + 24 || a1 < x0 - 24 || b0 > y1 + 24 || b1 < y0 - 24)) break;   // the next bullet
          x0 = std::min(x0, a0), x1 = std::max(x1, a1), y0 = std::min(y0, b0), y1 = std::max(y1, b1);
          for (unsigned v = 0; v < 3; ++v) {
            const SDL_FColor c = o.Colour(tris[j], v);
            const float m = std::max({c.r, c.g, c.b});
            if (m > most) most = m, best = c;
          }
        }
        if (most > 0) {
          const SDL_FColor full{best.r / most, best.g / most, best.b / most, 1};
          const float cx = (x0 + x1) * .5f, cy = (y0 + y1) * .5f, size = std::max(x1 - x0, y1 - y0) * .5f;
          o.Glow(cx, cy, std::max(size, 2.5f) * (2 + 1.5f * g) * scale, full, std::min(1.f, .6f * g));
          o.Glow(cx, cy, std::max(size, 1.5f) * 2 * scale, full, std::min(1.f, .8f * g));
        }
        i = j;
      }
      o.Flush(SDL_BLENDMODE_ADD, nullptr, true);
    }
    // lightning: a wide additive glow, then a hot whitened core
    auto bolts = [&](float width, float feather, float alpha, bool add, float whiten) {
      for (const auto& b : f.web.beams)
        if (b.role == DrawRole::bolt)
          o.Line(b.first.x, b.first.y, b.last.x, b.last.y, Cry(b.chroma, b.first.shade), Cry(b.chroma, b.last.shade),
                 std::max(.5f, width * scale * .5f - feather * .5f), feather, alpha, add, whiten);
      o.Flush(add ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND, nullptr, true);
    };
    if (k.bolt_glow) {
      const float bw = std::max(k.bolt_width, 1.f);
      bolts(bw * 2.5f, bw * 2.5f * scale, .35f, true, 0);
      bolts(bw * 1.2f, bw * scale, .5f, true, 0);
    }
    bolts(k.bolt_width > 0 ? k.bolt_width : k.line_width * .6f, 1, 1, false, k.bolt_glow ? .35f : 0);
    // sprites' pixels (the game's scaled dot matrices: points of light in space, so they feed the trails): squares
    for (const auto& p : f.stars)
      if (p.role == DrawRole::sprite) {
        const SDL_FColor c = Cry(p.colour >> 8, float(p.colour & 255));
        const float s = p.weight * scale * .5f, cx = o.X(p.x), cy = o.Y(p.y);
        o.Put(cx - s, cy - s, c), o.Put(cx + s, cy - s, c), o.Put(cx - s, cy + s, c);
        o.Put(cx + s, cy - s, c), o.Put(cx + s, cy + s, c), o.Put(cx - s, cy + s, c);
      }
    o.Flush(SDL_BLENDMODE_NONE, nullptr, true);
    // particles: solid discs with a 1 px soft rim (the rim's share picks the shape); power-ups kept bright
    std::array<std::vector<SDL_Vertex>, 7> dots;
    for (const auto& p : f.stars) {
      if (!is_dot(p.role)) continue;
      float shade = float(p.colour & 255);
      if (p.role == DrawRole::power_up) shade = std::max(shade, k.pup_floor * 255);
      float size = p.weight * k.particle;
      // spawn markers grow as they come in (t2k.exe: 200 / z, a third far off; owner: full size read as too big
      // from afar); the dot's brightness is the game's depth cue for it, so it stands in for the depth
      if (p.role == DrawRole::spawn) size *= k.spawn * (2.f / 3.f) * std::clamp(shade / 255.f, .3f, 1.f);
      const float ri = std::max(.7f, scale * .5f * size), r = ri + 1;
      const int t = 1 + std::clamp(int(std::lround((ri / r - .3f) / .6f * 5)), 0, 5);
      o.Dot(p.x, p.y, r, Cry(p.colour >> 8, shade));
      dots[t].insert(dots[t].end(), o.v.end() - 6, o.v.end());
      o.v.resize(o.v.size() - 6);
    }
    for (int t = 1; t < 7; ++t) std::swap(o.v, dots[t]), o.Flush(SDL_BLENDMODE_BLEND, soft[t], true), std::swap(o.v, dots[t]);
    if (k.pup_glow > 0) {
      for (const auto& p : f.stars)
        if (p.role == DrawRole::power_up)
          o.Glow(p.x, p.y, (2.5f + 1.5f * k.pup_glow) * scale, Cry(p.colour >> 8, 255), std::min(1.f, .35f * k.pup_glow));
      o.Flush(SDL_BLENDMODE_ADD, nullptr, true);
    }
    return o.lowest + 4 * scale;
  }

  // ---- drawing a field (Frogacuda's style)
  // Frogacuda's style (TriangleGpu::draw): stars as additive glow, then the triangles (opaque), then the beams as
  // additive glow. Returns the lowest page row touched (page pixels).
  float DrawField(const PhotonField& f, float scale, float horizontal) {
    float lowest = 0;
    auto px = [&](float x) { return (x + .5f) * scale; };
    auto glow_quads = [&](auto&& each) {
      verts.clear();
      auto append = [&](WebPoint a, WebPoint b, unsigned chroma, float weight, bool star) {
        const auto hue = decode_jaguar_colour(uint16_t((chroma << 8) | 255));
        const float dx = (b.x - a.x) / horizontal, dy = b.y - a.y, len = std::hypot(dx, dy);
        const float ux = len ? dx / len : 1, uy = len ? dy / len : 0, r = 4 * weight;
        auto quad = [&](float from, float to, float tex0, float tex1, float top, float bottom, float shade0, float shade1) {
          for (int corner : {0, 1, 2, 2, 1, 3}) {
            const bool end = corner & 1, lower = corner & 2;
            const float u = end ? to : from, v = lower ? r : -r;
            const float x = a.x + (u * ux - v * uy) * horizontal, y = a.y + u * uy + v * ux;
            SDL_Vertex vx;
            vx.position = {px(x), px(y)};
            vx.color = {hue.red / 255.f, hue.green / 255.f, hue.blue / 255.f, (end ? shade1 : shade0) / 255.f};
            vx.tex_coord = {end ? tex1 : tex0, lower ? bottom : top};
            verts.push_back(vx);
            lowest = std::max(lowest, vx.position.y);
          }
        };
        if (star) { quad(-r, r, 0, 255.999f, 0, 255.999f, a.shade, a.shade); return; }
        quad(-r, 0, 767.999f, 256, 0, 1023.999f, a.shade, a.shade);
        if (len > 0) quad(0, len, 768.5f, 768.5f, 0, 1023.999f, a.shade, b.shade);
        const float cap = len ? b.shade : a.shade;
        quad(len, len + r, 256, 767.999f, 0, 1023.999f, cap, cap);
      };
      each(append);
      if (verts.empty()) return;
      SDL_SetTextureBlendMode(white, additive);
      SDL_SetGPURenderState(ren, glow);
      SDL_RenderGeometry(ren, white, verts.data(), int(verts.size()), nullptr, 0);
      SDL_SetGPURenderState(ren, nullptr);
    };
    glow_quads([&](auto& append) {
      for (const auto& p : f.stars) {
        WebPoint point{p.x, p.y, float(p.colour & 255)};
        append(point, point, p.colour >> 8, p.weight, true);
      }
    });
    if (!f.web.triangles.empty()) {
      // his pages are multisampled (4 samples): here the triangles go to a target twice the page's size, then
      // down into the page (linear at half size = the four samples' mean), premultiplied over what's there
      SDL_Texture* page_target = SDL_GetRenderTarget(ren);
      float pw = 0, ph = 0;
      SDL_GetTextureSize(page_target, &pw, &ph);
      float sw = 0, sh = 0;
      if (smooth) SDL_GetTextureSize(smooth, &sw, &sh);
      if (!smooth || sw != 2 * pw || sh != 2 * ph) {
        if (smooth) Destroy(smooth);
        smooth = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, int(2 * pw), int(2 * ph));
        if (smooth) SDL_SetTextureScaleMode(smooth, SDL_SCALEMODE_LINEAR);
      }
      verts.clear();
      float top = 1e9f, low = 0;
      for (const auto& tri : f.web.triangles)
        for (unsigned i = 0; i < 3; ++i) {
          const auto& p = tri.points[i];
          const auto chroma = tri.multicolour ? tri.vertex_chroma[i] : tri.chroma;
          const auto hue = decode_jaguar_colour(uint16_t((unsigned(chroma) << 8) | 255));
          const float value = p.shade / (255.f * 255.f);
          SDL_Vertex vx;
          vx.position = {px(p.x), px(p.y)};
          vx.color = {std::min(1.f, hue.red * value), std::min(1.f, hue.green * value), std::min(1.f, hue.blue * value), 1};
          vx.tex_coord = {0, 0};
          verts.push_back(vx);
          lowest = std::max(lowest, vx.position.y);
          top = std::min(top, vx.position.y), low = std::max(low, vx.position.y);
        }
      SDL_SetTextureBlendMode(white, SDL_BLENDMODE_NONE);
      if (smooth) {
        // the rows they touch only (a page is mostly empty)
        const float y0 = std::clamp(std::floor(top) - 2, 0.f, ph), y1 = std::clamp(std::ceil(low) + 2, 0.f, ph);
        if (y1 > y0) {
          SDL_SetRenderTarget(ren, smooth);
          const SDL_Rect band{0, int(2 * y0), int(2 * pw), int(2 * (y1 - y0))};
          SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
          SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
          const SDL_FRect fband{float(band.x), float(band.y), float(band.w), float(band.h)};
          SDL_RenderFillRect(ren, &fband);
          for (auto& v : verts) v.position.x *= 2, v.position.y *= 2;
          SDL_RenderGeometry(ren, white, verts.data(), int(verts.size()), nullptr, 0);
          SDL_SetRenderTarget(ren, page_target);
          SDL_SetTextureBlendMode(smooth, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
          const SDL_FRect src{0, 2 * y0, 2 * pw, 2 * (y1 - y0)}, dst{0, y0, pw, y1 - y0};
          SDL_RenderTexture(ren, smooth, &src, &dst);
        }
      } else {
        SDL_RenderGeometry(ren, white, verts.data(), int(verts.size()), nullptr, 0);
      }
    }
    glow_quads([&](auto& append) {
      for (const auto& b : f.web.beams) append(b.first, b.last, b.chroma, b.weight, false);
    });
    return lowest + 4 * scale;
  }
};

Page::~Page() {
  owner.GiveBack(tex, scale);
  owner.GiveBack(light, scale);
}

std::shared_ptr<RasterPage> Page::clone() {
  auto copy = owner.NewPage(scale, this);
  if (copy) copy->bottom = bottom;
  return copy;
}

void Page::finish_text(RasterText& raw) {
  Timed timed(kText);
  auto& text = static_cast<Text&>(raw);
  const auto& b = text.bounds;
  if (b.right <= b.left || b.bottom <= b.top) return;
  ++g_stats.texts;
  SDL_Renderer* ren = owner.ren;
  if (!owner.ink || owner.ink_w != int(text.w) || owner.ink_h != int(text.h)) {
    if (owner.ink) SDL_DestroyTexture(owner.ink), ++g_freed[4];
    owner.ink = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, int(text.w), int(text.h));
    if (!owner.ink) return;
    SDL_SetTextureScaleMode(owner.ink, SDL_SCALEMODE_NEAREST);
    owner.ink_w = int(text.w), owner.ink_h = int(text.h);
  }
  const SDL_Rect area{int(b.left), int(b.top), int(b.right - b.left), int(b.bottom - b.top)};
  SDL_UpdateTexture(owner.ink, &area, text.buffer.data() + size_t(b.top) * text.w + b.left, int(text.w * 4));
  // his scanout shows ink over the page where it has any: the same as drawing it in (alpha 0 or 255)
  SDL_SetTextureBlendMode(owner.ink, SDL_BLENDMODE_BLEND);
  TargetScope target(ren, tex);
  const SDL_FRect src{float(area.x), float(area.y), float(area.w), float(area.h)};
  const SDL_FRect dst{src.x * scale, src.y * scale, src.w * scale, src.h * scale};
  SDL_RenderTexture(ren, owner.ink, &src, &dst);
  if (light) {   // his text layer (pixel art he batches: title, score entry) gives light too
    SDL_SetRenderTarget(ren, light);
    SDL_RenderTexture(ren, owner.ink, &src, &dst);
  }
  bottom = std::max(bottom, b.bottom * scale);
}

void Page::erase(std::span<const PageRect> areas) {
  Timed timed(kErase);
  SDL_Renderer* ren = owner.ren;
  ++g_stats.erases;
  TargetScope target(ren, tex);
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
  std::vector<SDL_FRect> rects;
  rects.reserve(areas.size());
  for (auto r : areas) rects.push_back({float(r.left), float(r.top), float(r.right - r.left), float(r.bottom - r.top)});
  if (rects.empty()) return;
  SDL_RenderFillRects(ren, rects.data(), int(rects.size()));
  if (light) {
    SDL_SetRenderTarget(ren, light);
    SDL_RenderFillRects(ren, rects.data(), int(rects.size()));
  }
}

void Page::read(const std::function<void(const uint32_t*, size_t)>& consume) {
  Timed timed(kRead);
  SDL_Renderer* ren = owner.ren;
  TargetScope target(ren, tex);
  ++g_stats.reads;
  SDL_Surface* s = SDL_RenderReadPixels(ren, nullptr);
  if (!s) throw std::runtime_error(std::string("GPU page read failed: ") + SDL_GetError());
  SDL_Surface* c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_ARGB8888);
  SDL_DestroySurface(s);
  if (!c) throw std::runtime_error("GPU page read: no ARGB copy");
  try {
    consume(static_cast<const uint32_t*>(c->pixels), size_t(c->pitch / 4));
  } catch (...) {
    SDL_DestroySurface(c);
    throw;
  }
  SDL_DestroySurface(c);
}

}  // namespace

std::unique_ptr<TriangleRasterizer> Create(SDL_Renderer* renderer) {
  SDL_GPUDevice* device = renderer ? SDL_GetGPURendererDevice(renderer) : nullptr;
  if (!device || !gpushader::Usable(device)) return {};
  auto gpu = std::make_unique<Gpu>(renderer, device);
  if (!gpu->Init()) {
    SDL_Log("t2kn_gpu: %s", SDL_GetError());
    return {};
  }
  return gpu;
}

void SetStyle(TriangleRasterizer& r, Style s, const Look& look) {
  if (auto* g = dynamic_cast<Gpu*>(&r)) g->style = s, g->look = look;
}

std::string TakeTimes() {
  static const char* names[kKinds] = {"draw", "scan", "text", "read", "erase", "new", "store", "feedback", "special", "(scan's map upload)"};
  std::string out;
  char buf[48];
  for (int k = 0; k < kKinds; ++k) {
    if (g_time[k] >= 500000) {
      std::snprintf(buf, sizeof buf, " %s %.1f", names[k], g_time[k] / 1e6);
      out += buf;
    }
    g_time[k] = 0;
  }
  std::snprintf(buf, sizeof buf, " targets %u freed %u/%u/%u/%u/%u", g_targets, g_freed[0], g_freed[1], g_freed[2],
                g_freed[3], g_freed[4]);
  out += buf;
  g_targets = 0;
  for (auto& f : g_freed) f = 0;
  if (g_new_states || g_new_textures) {
    std::snprintf(buf, sizeof buf, " (new states %u, pages %u)", g_new_states, g_new_textures);
    out += buf;
  }
  g_new_states = g_new_textures = 0;
  return out;
}

FeedbackShader* Feedback(TriangleRasterizer& r) { return dynamic_cast<Gpu*>(&r); }

SDL_Texture* PictureTexture(const RasterPicture& p) {
  auto* pic = dynamic_cast<const Picture*>(&p);
  return pic ? pic->tex : nullptr;
}

SDL_Texture* LightTexture(const RasterPicture& p) {
  auto* pic = dynamic_cast<const Picture*>(&p);
  return pic && pic->has_light ? pic->light : nullptr;
}

}  // namespace t2kn_gpu
