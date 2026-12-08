// t2kn_view.cpp - see t2kn_view.h. Ported from main.cpp's present (the emulated t2k.exe); keep the two alike.
#include "t2kn_view.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "crt.h"
#include "remaster.h"
#include "settings.h"

namespace t2kn_view {
namespace {

struct Sharp { SDL_Texture* big = nullptr; int k = 0, w = 0, h = 0; };
Sharp g_pic_sharp, g_hud_sharp;
SDL_Texture* g_tex = nullptr;      // the picture
SDL_Texture* g_hudtex = nullptr;   // screen3's HUD rows, 384 x 48
SDL_Texture* g_scene = nullptr;    // everything, window-sized (then the CRT draws it)
SDL_Texture* g_fb_last = nullptr;  // the native scar feedback: the last frame shown and the next step
SDL_Texture* g_fb_next = nullptr;
int g_tw = 0, g_th = 0, g_sw = 0, g_sh = 0;
uint64_t g_fb_serial = 0, g_fb_step_at = 0, g_fb_step_gap = 0;
bool g_fb_have_prev = false;
constexpr double kFrameNs = 1e9 * 1001 / 60000;   // NTSC

}  // namespace

SDL_FRect PictureRect(int ww, int wh) {
  float sw = float(wh) * 4.f / 3.f, sh = float(wh);
  if (sw > ww) { sw = float(ww); sh = sw * 3.f / 4.f; }
  return SDL_FRect{(ww - sw) / 2, (wh - sh) / 2, sw, sh};
}

void Draw(SDL_Renderer* ren, const Frame& f) {
  int ww = 0, wh = 0;
  SDL_GetRenderOutputSize(ren, &ww, &wh);
  if (ww <= 0 || wh <= 0 || !f.argb || !f.width) return;
  crt::LoadSettings();
  const bool use_crt = crt::Mode() > 0;
  if (!g_scene || g_sw != ww || g_sh != wh) {
    for (SDL_Texture** t : {&g_fb_last, &g_fb_next}) {
      if (*t) SDL_DestroyTexture(*t);
      *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, ww, wh);
      SDL_SetTextureBlendMode(*t, SDL_BLENDMODE_NONE);
    }
    if (g_scene) SDL_DestroyTexture(g_scene);
    g_scene = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, ww, wh);
    SDL_SetTextureBlendMode(g_scene, SDL_BLENDMODE_NONE);
    SDL_SetTextureScaleMode(g_scene, SDL_SCALEMODE_LINEAR);
    g_sw = ww; g_sh = wh;
  }
  bool changed = f.changed;
  if (!g_tex || g_tw != int(f.width) || g_th != int(f.height)) {
    if (g_tex) SDL_DestroyTexture(g_tex);
    g_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, int(f.width), int(f.height));
    SDL_SetTextureBlendMode(g_tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(g_tex, SDL_SCALEMODE_LINEAR);
    g_tw = int(f.width); g_th = int(f.height);
    changed = true;
  }
  SDL_SetRenderTarget(ren, g_scene);
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
  SDL_RenderClear(ren);
  const SDL_FRect dst = PictureRect(ww, wh);
  // HUD layer: screen3 (0, 0) is picture (-24, 14) in the emulator's picture (measured); the native picture is
  // framed the same way (its scanout starts at the same line / column: checked with T2KN_RM_ALIGN).
  constexpr int kHudX = -24, kHudY = 14;
  const host::Frame& hud = remaster::Hud();
  const int hud_h = hud.pixels.empty() ? 0 : std::min(f.hud_rows, int(hud.height));
  const std::string filter = settings::Str("picture_filter", "sharp");
  const bool sharp = filter != "smooth";
  static std::vector<uint32_t> hud_px(384 * 48);
  if (changed) {
    if (f.hud_layer) {
      if (!g_hudtex) {
        g_hudtex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 384, 48);
        SDL_SetTextureBlendMode(g_hudtex, SDL_BLENDMODE_BLEND);
      }
      std::fill(hud_px.begin(), hud_px.end(), 0u);
      for (int hy = 0; hy < hud_h && hy < 48; ++hy)
        for (int hx = 0; hx < 384 && hx < int(hud.width); ++hx) hud_px[size_t(hy) * 384 + hx] = hud.pixels[size_t(hy) * hud.width + hx];
      SDL_UpdateTexture(g_hudtex, nullptr, hud_px.data(), 384 * 4);
    }
    SDL_UpdateTexture(g_tex, nullptr, f.argb->data(), int(f.width * 4));
  }
  const int k = std::clamp(int(std::ceil(dst.h / float(f.height))), 1, 12);
  bool cleared = false;
  // Sharp bilinear: the source scaled up k times with nearest into a target, then fitted with linear filtering.
  auto prep = [&](Sharp& sh, SDL_Texture* src, int w, int h, bool dirty) {
    if (!sharp) { SDL_SetTextureScaleMode(src, SDL_SCALEMODE_LINEAR); return; }
    bool fresh = false;
    if (!sh.big || sh.k != k || sh.w != w || sh.h != h) {
      if (sh.big) SDL_DestroyTexture(sh.big);
      sh.big = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w * k, h * k);
      SDL_SetTextureBlendMode(sh.big, SDL_BLENDMODE_BLEND);
      SDL_SetTextureScaleMode(sh.big, SDL_SCALEMODE_LINEAR);
      sh.k = k; sh.w = w; sh.h = h;
      fresh = true;
    }
    if (!sh.big || !(dirty || fresh)) return;
    SDL_SetRenderTarget(ren, sh.big);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
    SDL_RenderClear(ren);
    SDL_SetTextureScaleMode(src, SDL_SCALEMODE_NEAREST);
    SDL_SetTextureBlendMode(src, SDL_BLENDMODE_NONE);
    SDL_RenderTexture(ren, src, nullptr, nullptr);
    SDL_SetTextureBlendMode(src, SDL_BLENDMODE_BLEND);
    SDL_SetRenderTarget(ren, g_scene);
    cleared = true;
  };
  auto blit = [&](const Sharp& sh, SDL_Texture* src, const SDL_FRect* s, const SDL_FRect* d) {
    if (!sharp || !sh.big) { SDL_RenderTexture(ren, src, s, d); return; }
    if (!s) { SDL_RenderTexture(ren, sh.big, nullptr, d); return; }
    SDL_FRect sk{s->x * sh.k, s->y * sh.k, s->w * sh.k, s->h * sh.k};
    SDL_RenderTexture(ren, sh.big, &sk, d);
  };
  prep(g_pic_sharp, g_tex, int(f.width), int(f.height), changed);
  if (f.hud_layer && g_hudtex) prep(g_hud_sharp, g_hudtex, 384, 48, changed);
  if (cleared) {
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
  }
  // Our layer.
  remaster::SetLineWidth(float(settings::Num("remaster_line_width", 1.5)));
  remaster::SetEffects(float(settings::Num("remaster_bolt_width", 2.0)), settings::Num("remaster_bolt_glow", 1) != 0,
                       float(settings::Num("remaster_particle_size", 1.4)), float(settings::Num("remaster_shot_glow", 0.5)),
                       float(settings::Num("remaster_shot_size", 0.5)));
  remaster::SetPowerUps(float(settings::Num("remaster_pup_floor", 0.7)), float(settings::Num("remaster_pup_glow", 1.0)));
  remaster::SetSpawnSize(float(settings::Num("remaster_spawn_size", 2.5)));
  remaster::SetInterpolate(settings::Num("remaster_interpolate", 1) != 0);
  remaster::SetFeedback(settings::Num("remaster_feedback", 1) != 0);
  remaster::SetWindow(dst, ww, wh, f.width, f.height);
  remaster::Interpolate(float(std::clamp(f.t, 0.0, 1.0)));
  float corners[4][2], dim = 0;
  uint64_t serial = 0;
  bool melt = false, scar_scene = false;
  if (remaster::ScarMap(dst, f.width, f.height, ww, wh, corners, &dim, &serial, &melt)) {
    // A scar scene: the feedback steps once per published scene (the last frame through the map, dimmed, then the
    // scene's own draws on top); the latest step shows under the overlays.
    if (serial != g_fb_serial) {
      SDL_SetRenderTarget(ren, g_fb_next);
      SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
      SDL_RenderClear(ren);
      crt::Melt m{float(settings::Num("melt_wobble", 0.010)), float(settings::Num("melt_drip", 0.006)),
                  float(settings::Num("melt_blob", 0.35)), serial,
                  float(settings::Num("melt_spin", 1.0) * 3.14159265 / 180.0), float(settings::Num("melt_mosaic", 0.15)),
                  float(settings::Num("melt_mosaic_size", 12) / 240.0)};
      crt::DrawScar(ren, g_fb_last, corners, ww, wh, dim, melt ? &m : nullptr);
      remaster::Interpolate(1.f);
      remaster::SetHardPixels(true);
      remaster::Draw(ren, dst, f.width, f.height);
      remaster::SetHardPixels(false);
      std::swap(g_fb_last, g_fb_next);
      const uint64_t tnow = SDL_GetTicksNS();
      g_fb_have_prev = g_fb_serial != 0 && g_fb_step_at != 0;
      g_fb_step_gap = g_fb_step_at ? std::clamp<uint64_t>(tnow - g_fb_step_at, uint64_t(kFrameNs), uint64_t(kFrameNs * 8)) : 0;
      g_fb_step_at = tnow;
      g_fb_serial = serial;
      SDL_SetRenderTarget(ren, g_scene);
    }
    double a = 1.0;
    if (g_fb_have_prev && g_fb_step_gap && !f.paused && settings::Num("remaster_interpolate", 1) != 0)
      a = std::clamp(double(SDL_GetTicksNS() - g_fb_step_at) / double(g_fb_step_gap), 0.0, 1.0);
    if (a < 1.0) {
      SDL_RenderTexture(ren, g_fb_next, nullptr, nullptr);
      SDL_SetTextureBlendMode(g_fb_last, SDL_BLENDMODE_BLEND);
      SDL_SetTextureAlphaModFloat(g_fb_last, float(a));
      SDL_RenderTexture(ren, g_fb_last, nullptr, nullptr);
      SDL_SetTextureAlphaModFloat(g_fb_last, 1.f);
      SDL_SetTextureBlendMode(g_fb_last, SDL_BLENDMODE_NONE);
    } else {
      SDL_RenderTexture(ren, g_fb_last, nullptr, nullptr);
    }
    scar_scene = true;
  } else {
    remaster::Draw(ren, dst, f.width, f.height);
  }
  // The game's picture over ours (text, what isn't ours), then the HUD layer.
  blit(g_pic_sharp, g_tex, nullptr, &dst);
  if (f.hud_layer && g_hudtex) {
    const float sx = dst.w / float(f.width), sy = dst.h / float(f.height);
    // The strip's content in clusters (columns with pixels, gaps of 16+ empty columns between), each to the nearer
    // top corner whole; two bands of rows (score + warp pyramids 0-29, lives 30-46) clustered apart (main.cpp).
    auto part = [&](float x0, float x1, int y0, int y1, float dx, float dy) {
      SDL_FRect s{x0, float(y0), x1 - x0, float(y1 - y0)};
      SDL_FRect d{dst.x + (x0 + kHudX) * sx + dx, dst.y + (kHudY + y0) * sy + dy, (x1 - x0) * sx, (y1 - y0) * sy};
      blit(g_hud_sharp, g_hudtex, &s, &d);
    };
    constexpr int kLivesRow = 30;
    for (auto [y0, y1] : {std::pair{0, std::min(kLivesRow, hud_h)}, std::pair{std::min(kLivesRow, hud_h), hud_h}}) {
      std::vector<bool> lit(384, false);
      for (int hy = y0; hy < y1; ++hy)
        for (int hx = 0; hx < 384 && hx < int(hud.width); ++hx)
          if (hud.pixels[size_t(hy) * hud.width + hx]) lit[hx] = true;
      for (int x = 0; x < 384;) {
        if (!lit[x]) { ++x; continue; }
        int x0 = x, x1 = x, gap = 0;
        for (; x < 384 && gap < 16; ++x) {
          if (lit[x]) x1 = x, gap = 0;
          else ++gap;
        }
        const bool left = (x0 + x1) / 2 < 192;
        part(float(std::max(0, x0 - 2)), float(std::min(384, x1 + 3)), y0, y1, left ? -dst.x : dst.x, -dst.y);
      }
    }
  }
  if (!scar_scene) {   // the feedback starts from what was shown last
    SDL_SetRenderTarget(ren, g_fb_last);
    SDL_RenderTexture(ren, g_scene, nullptr, nullptr);
  }
  SDL_SetRenderTarget(ren, nullptr);
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
  SDL_RenderClear(ren);
  if (use_crt) crt::DrawPicture(ren, g_scene, SDL_FRect{0, 0, float(ww), float(wh)}, ww * float(f.width) / dst.w, wh * float(f.height) / dst.h);
  else SDL_RenderTexture(ren, g_scene, nullptr, nullptr);
}

}  // namespace t2kn_view
