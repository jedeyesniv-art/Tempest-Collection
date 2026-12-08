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
struct TargetScope {
  SDL_Renderer* ren;
  SDL_Texture* was;
  TargetScope(SDL_Renderer* r, SDL_Texture* t) : ren(r), was(SDL_GetRenderTarget(r)) { SDL_SetRenderTarget(r, t); }
  ~TargetScope() { SDL_SetRenderTarget(ren, was); }
};

class Gpu;

struct Picture final : RasterPicture {
  SDL_Renderer* ren = nullptr;
  SDL_Texture* tex = nullptr;
  unsigned width = 0, height = 0;
  ~Picture() override {
    if (tex) SDL_DestroyTexture(tex);
  }
  void download(std::vector<uint32_t>& rgb) const override {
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
  unsigned scale, bottom = 0;
  Page(Gpu& o, SDL_Texture* t, unsigned s) : owner(o), tex(t), scale(s) {}
  ~Page() override;
  std::shared_ptr<RasterPage> clone() override;
  unsigned drawn_rows() const override { return bottom; }
  std::shared_ptr<RasterText> begin_text(unsigned w, unsigned h) override {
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

class Gpu final : public TriangleRasterizer {
 public:
  SDL_Renderer* ren;
  SDL_GPUDevice* device;
  Style style = Style::frogacuda;
  SDL_GPURenderState* glow = nullptr;
  SDL_GPUShader* glow_shader = nullptr;
  SDL_GPUShader* scan_shader = nullptr;
  SDL_GPUSampler* point = nullptr;
  SDL_Texture* white = nullptr;   // the textured vertex path (uv passed through); triangles' colour x white
  SDL_Texture* blank = nullptr;   // an unused page binding
  SDL_Texture* map = nullptr;     // the scan map (two texels a record)
  SDL_Texture* ink = nullptr;     // text upload
  int map_w = 0, map_h = 0, ink_w = 0, ink_h = 0;
  std::vector<uint32_t> map_rows;
  std::map<std::array<SDL_GPUTexture*, 9>, SDL_GPURenderState*> scan_states;
  std::vector<std::pair<unsigned, SDL_Texture*>> free_pages;   // (scale, texture)
  std::vector<std::shared_ptr<Picture>> pictures;
  std::vector<SDL_Vertex> verts;
  SDL_BlendMode additive = SDL_BLENDMODE_INVALID;

  Gpu(SDL_Renderer* r, SDL_GPUDevice* d) : ren(r), device(d) {}
  ~Gpu() override {
    for (auto& [key, state] : scan_states) SDL_DestroyGPURenderState(state);
    if (glow) SDL_DestroyGPURenderState(glow);
    if (scan_shader) SDL_ReleaseGPUShader(device, scan_shader);
    if (glow_shader) SDL_ReleaseGPUShader(device, glow_shader);
    if (point) SDL_ReleaseGPUSampler(device, point);
    for (auto& [s, t] : free_pages) SDL_DestroyTexture(t);
    for (SDL_Texture* t : {white, blank, map, ink})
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
    additive = SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD,
                                          SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
    return true;
  }

  // Pages: textures pooled by scale (a page is cloned for every picture drawn).
  SDL_Texture* TakeTexture(unsigned scale) {
    for (size_t i = 0; i < free_pages.size(); ++i)
      if (free_pages[i].first == scale) {
        SDL_Texture* t = free_pages[i].second;
        free_pages.erase(free_pages.begin() + i);
        return t;
      }
    SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, int(kWidth * scale),
                                       int(kHeight * scale));
    if (t) {
      SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
      ForgetStates();   // a new GPU texture: cached bindings may name a destroyed one's address
    }
    return t;
  }
  void GiveBack(SDL_Texture* t, unsigned scale) {
    if (!t) return;
    // keep a few of each scale; a scale change drops the rest
    size_t same = 0;
    for (auto& [s, tex] : free_pages) same += s == scale;
    if (same < 12) free_pages.push_back({scale, t});
    else SDL_DestroyTexture(t), ForgetStates();
  }
  void ForgetStates() {
    for (auto& [key, state] : scan_states) SDL_DestroyGPURenderState(state);
    scan_states.clear();
  }
  std::shared_ptr<Page> NewPage(unsigned scale, SDL_Texture* copy_of = nullptr) {
    SDL_Texture* t = TakeTexture(scale);
    if (!t) return {};
    TargetScope target(ren, t);
    if (copy_of) {
      SDL_SetTextureBlendMode(copy_of, SDL_BLENDMODE_NONE);
      SDL_RenderTexture(ren, copy_of, nullptr, nullptr);
    } else {
      SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
      SDL_RenderClear(ren);
    }
    return std::make_shared<Page>(*this, t, scale);
  }

  // ---- TriangleRasterizer
  std::shared_ptr<RasterPage> create_page(unsigned scale) override { return NewPage(scale); }

  bool draw_page(RasterPage& raw, const PhotonField& f, unsigned scale, float horizontal) override {
    auto& page = static_cast<Page&>(raw);
    TargetScope target(ren, page.tex);
    const float bottom = DrawField(f, float(scale), horizontal);
    page.bottom = std::max(page.bottom, unsigned(std::clamp(bottom, 0.f, float(kHeight * scale))));
    return true;
  }

  std::shared_ptr<RasterPicture> scan_pages(const std::array<RasterPage*, 3>& layers,
                                            const std::array<RasterPage*, 6>& sides, std::span<const uint32_t> records,
                                            unsigned w, unsigned h, unsigned scale) override {
    // the map: `w` records a row, two texels a record
    const size_t count = records.size() / 2;
    const int rows = int((count + w - 1) / w);
    if (!map || map_w != int(2 * w) || map_h < rows) {
      if (map) SDL_DestroyTexture(map);
      map = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, int(2 * w), rows);
      if (!map) return {};
      SDL_SetTextureScaleMode(map, SDL_SCALEMODE_NEAREST);
      SDL_SetTextureBlendMode(map, SDL_BLENDMODE_NONE);
      map_w = int(2 * w), map_h = rows;
    }
    map_rows.assign(size_t(map_w) * rows, 0);
    std::memcpy(map_rows.data(), records.data(), records.size() * 4);
    SDL_Rect area{0, 0, map_w, rows};
    if (!SDL_UpdateTexture(map, &area, map_rows.data(), map_w * 4)) return {};
    std::array<SDL_GPUTexture*, 9> key{};
    for (unsigned i = 0; i < 3; ++i) key[i] = GpuTexture(layers[i] ? static_cast<Page*>(layers[i])->tex : blank);
    for (unsigned i = 0; i < 6; ++i) key[3 + i] = GpuTexture(sides[i] ? static_cast<Page*>(sides[i])->tex : blank);
    SDL_GPURenderState*& state = scan_states[key];
    if (!state) {
      std::array<SDL_GPUTextureSamplerBinding, 9> bind{};
      for (unsigned i = 0; i < 9; ++i) bind[i] = {key[i], point};
      SDL_GPURenderStateCreateInfo info{};
      info.fragment_shader = scan_shader;
      info.num_sampler_bindings = 9;
      info.sampler_bindings = bind.data();
      state = SDL_CreateGPURenderState(ren, &info);
      if (!state) {
        scan_states.erase(key);
        return {};
      }
    }
    // a picture from the pool (one nobody holds any more), sized for this scan
    std::shared_ptr<Picture> pic;
    for (auto& p : pictures)
      if (p.use_count() == 1) { pic = p; break; }
    if (!pic) pictures.push_back(pic = std::make_shared<Picture>());
    pic->ren = ren;
    if (!pic->tex || pic->width != w * scale || pic->height != h * scale) {
      if (pic->tex) SDL_DestroyTexture(pic->tex);
      pic->tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, int(w * scale), int(h * scale));
      if (!pic->tex) return {};
      pic->width = w * scale, pic->height = h * scale;
    }
    const uint32_t info[4] = {scale, w, w * scale, h * scale};
    SDL_SetGPURenderStateFragmentUniforms(state, 0, info, sizeof info);
    TargetScope target(ren, pic->tex);
    SDL_SetGPURenderState(ren, state);
    const float W = float(w * scale), H = float(h * scale);
    const SDL_FColor c{1, 1, 1, 1};
    const SDL_Vertex quad[4] = {{{0, 0}, c, {0, 0}}, {{W, 0}, c, {1, 0}}, {{0, H}, c, {0, 1}}, {{W, H}, c, {1, 1}}};
    const int index[6] = {0, 1, 2, 2, 1, 3};
    SDL_RenderGeometry(ren, map, quad, 4, index, 6);
    SDL_SetGPURenderState(ren, nullptr);
    return pic;
  }

  // CPU tiles: not offered (his CPU path draws them).
  bool rasterize(std::span<const WebTriangle>, unsigned, TriangleTile&) override { return false; }

  // ---- drawing a field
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
      verts.clear();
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
        }
      SDL_SetTextureBlendMode(white, SDL_BLENDMODE_NONE);
      SDL_RenderGeometry(ren, white, verts.data(), int(verts.size()), nullptr, 0);
    }
    glow_quads([&](auto& append) {
      for (const auto& b : f.web.beams) append(b.first, b.last, b.chroma, b.weight, false);
    });
    return lowest + 4 * scale;
  }
};

Page::~Page() { owner.GiveBack(tex, scale); }

std::shared_ptr<RasterPage> Page::clone() {
  auto copy = owner.NewPage(scale, tex);
  if (copy) copy->bottom = bottom;
  return copy;
}

void Page::finish_text(RasterText& raw) {
  auto& text = static_cast<Text&>(raw);
  const auto& b = text.bounds;
  if (b.right <= b.left || b.bottom <= b.top) return;
  SDL_Renderer* ren = owner.ren;
  if (!owner.ink || owner.ink_w != int(text.w) || owner.ink_h != int(text.h)) {
    if (owner.ink) SDL_DestroyTexture(owner.ink);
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
  bottom = std::max(bottom, b.bottom * scale);
}

void Page::erase(std::span<const PageRect> areas) {
  SDL_Renderer* ren = owner.ren;
  TargetScope target(ren, tex);
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
  std::vector<SDL_FRect> rects;
  rects.reserve(areas.size());
  for (auto r : areas) rects.push_back({float(r.left), float(r.top), float(r.right - r.left), float(r.bottom - r.top)});
  if (!rects.empty()) SDL_RenderFillRects(ren, rects.data(), int(rects.size()));
}

void Page::read(const std::function<void(const uint32_t*, size_t)>& consume) {
  SDL_Renderer* ren = owner.ren;
  TargetScope target(ren, tex);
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

void SetStyle(TriangleRasterizer& r, Style s) {
  if (auto* g = dynamic_cast<Gpu*>(&r)) g->style = s;
}

SDL_Texture* PictureTexture(const RasterPicture& p) {
  auto* pic = dynamic_cast<const Picture*>(&p);
  return pic ? pic->tex : nullptr;
}

}  // namespace t2kn_gpu
