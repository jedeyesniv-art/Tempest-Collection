// launcher_view.cpp - the launcher's look; see launcher_view.h. A port of tools/launcher_mockup/index.html to SDL's 2D
// renderer: glow = additive soft sprites (a gaussian dot, a beam profile for lines), blurred backdrops made once on the
// CPU from the covers, feedback backgrounds (T3K, Space Giraffe) in two render-target textures.
#include "launcher_view.h"

#include "pixfont.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>

namespace fs = std::filesystem;

namespace lview {
namespace {

constexpr float kPi = 3.14159265f;

struct Col { float r, g, b; };

struct Style {          // per game: accent colour, motion (0 calm .. 1 wild)
  const char* id;
  Col accent;
  float motion;
};
const Style kStyles[] = {
    {"t81", {90 / 255.f, 200 / 255.f, 1.f}, 0.15f}, {"t2k", {1.f, 200 / 255.f, 40 / 255.f}, 0.55f},
    {"t3k", {1.f, 80 / 255.f, 1.f}, 0.8f},          {"sg", {120 / 255.f, 1.f, 120 / 255.f}, 1.0f},
    {"txk", {80 / 255.f, 200 / 255.f, 1.f}, 0.3f},  {"t4k", {80 / 255.f, 120 / 255.f, 1.f}, 0.45f},
    {"more", {1.f, 190 / 255.f, 60 / 255.f}, 0.35f},   // MORE LLAMASOFT: llama gold
    {"jukebox", {1.f, 110 / 255.f, 60 / 255.f}, 0.5f},  // TEMPEST JUKEBOX: neon tube orange
    {"txkpc", {190 / 255.f, 120 / 255.f, 1.f}, 0.3f},   // (the jukebox's TxK PC beta: its card's purple)
};
// The jukebox's four games, in their own panels' colours (the jukebox page's headings, ticks and lights).
const char* const kJukeGames[4] = {"t2k", "t3k", "txk", "txkpc"};
const Style& StyleOf(const std::string& id) {
  for (const Style& s : kStyles)
    if (id == s.id) return s;
  return kStyles[0];
}

Col Hsl(float h, float s, float l) {   // h in degrees, s / l 0..1
  h = std::fmod(std::fmod(h, 360.f) + 360.f, 360.f) / 60.f;
  const float c = (1 - std::fabs(2 * l - 1)) * s, x = c * (1 - std::fabs(std::fmod(h, 2.f) - 1)), m = l - c / 2;
  Col o{};
  switch (int(h)) {
    case 0: o = {c, x, 0}; break;
    case 1: o = {x, c, 0}; break;
    case 2: o = {0, c, x}; break;
    case 3: o = {0, x, c}; break;
    case 4: o = {x, 0, c}; break;
    default: o = {c, 0, x}; break;
  }
  return {o.r + m, o.g + m, o.b + m};
}

// The 5x7 pixel font (system text, T3K style) is pixfont.cpp's (shared with the settings menus).

// ---- textures made at start ----
SDL_Texture* g_dot = nullptr;        // gaussian dot (white, alpha)
SDL_Texture* g_beam = nullptr;       // a line's cross profile (white, alpha by v)
SDL_Texture* g_vignette = nullptr;   // black, alpha rising to the edges
SDL_Texture* g_radial = nullptr;     // white, alpha 1 in the middle -> 0

struct Art {
  SDL_Texture* cover = nullptr;
  SDL_Texture* blur = nullptr;   // the cover, tiny and blurred: the backdrop
  SDL_Texture* logo = nullptr;
  SDL_Texture* logo_glow = nullptr;   // the logo's alpha, blurred, white
  float logo_w = 0, logo_h = 0;
  SDL_Texture* fb[2] = {nullptr, nullptr};   // feedback backgrounds
  int fb_cur = 0;
  bool fb_live = false;
  std::string name;   // the art's file names (<name>.png, <name>_logo.png)
};

SDL_Renderer* g_ren = nullptr;
std::vector<Entry> g_entries;
std::vector<Art> g_art;
fs::path g_dir;
std::vector<float> g_fades;   // background crossfade per entry
float g_pos = 0.f;            // eased scroll position
double g_time = 0.0;
int g_warp = -1;
std::string g_extra_hint;
float g_motion = 1.f;   // SetMotion
// the MORE LLAMASOFT list
std::vector<MoreItem> g_more;
std::vector<SDL_Texture*> g_more_art;
int g_more_ours = -1;
float g_more_scroll = 0.f;
bool g_more_snap = true;   // the first frame jumps to the selection
// the TEMPEST JUKEBOX page
SDL_Texture* g_juke_machine = nullptr;   // <art dir>/jukebox_machine.png (tools/jukebox_art.py)
float g_juke_machine_aspect = 0.58f;
float g_juke_level = 0.f, g_juke_glow = 0.f;   // the music's loudness, and the lights' (eased)
float g_juke_scroll = 0.f;
JukeNow g_juke_now;
float g_juke_show = 0.f;   // the mini player on the other screens (eased in / out)
float g_juke_bars = 0.f;   // their level bars (while music plays)
bool g_juke_snap = true;
double g_warp_t = 0.0;
int g_w = 0, g_h = 0;

SDL_Texture* MakeTexture(SDL_Surface* s, SDL_BlendMode mode) {
  SDL_Texture* t = SDL_CreateTextureFromSurface(g_ren, s);
  if (t) {
    SDL_SetTextureBlendMode(t, mode);
    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
  }
  return t;
}

// A white RGBA surface whose alpha is f(x, y) in 0..1 (x, y in 0..1).
template <typename F>
SDL_Texture* AlphaTexture(int w, int h, F f, Col c = {1, 1, 1}, SDL_BlendMode mode = SDL_BLENDMODE_ADD) {
  SDL_Surface* s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
  if (!s) return nullptr;
  for (int y = 0; y < h; ++y) {
    uint8_t* row = static_cast<uint8_t*>(s->pixels) + y * s->pitch;
    for (int x = 0; x < w; ++x) {
      const float a = std::clamp(f((x + 0.5f) / w, (y + 0.5f) / h), 0.f, 1.f);
      row[x * 4 + 0] = uint8_t(c.r * 255);
      row[x * 4 + 1] = uint8_t(c.g * 255);
      row[x * 4 + 2] = uint8_t(c.b * 255);
      row[x * 4 + 3] = uint8_t(a * 255 + 0.5f);
    }
  }
  SDL_Texture* t = MakeTexture(s, mode);
  SDL_DestroySurface(s);
  return t;
}

// Box blur of an RGBA32 surface, in place (n passes of radius r: close to a gaussian).
void Blur(SDL_Surface* s, int r, int n) {
  const int w = s->w, h = s->h;
  std::vector<float> a(size_t(w) * h * 4), b(a.size());
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w * 4; ++x) a[size_t(y) * w * 4 + x] = static_cast<uint8_t*>(s->pixels)[y * s->pitch + x];
  for (int pass = 0; pass < n; ++pass) {
    for (int dir = 0; dir < 2; ++dir) {
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
          for (int c = 0; c < 4; ++c) {
            float sum = 0;
            int cnt = 0;
            for (int k = -r; k <= r; ++k) {
              const int xx = dir == 0 ? std::clamp(x + k, 0, w - 1) : x, yy = dir == 1 ? std::clamp(y + k, 0, h - 1) : y;
              sum += a[(size_t(yy) * w + xx) * 4 + c];
              ++cnt;
            }
            b[(size_t(y) * w + x) * 4 + c] = sum / cnt;
          }
      std::swap(a, b);
    }
  }
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w * 4; ++x)
      static_cast<uint8_t*>(s->pixels)[y * s->pitch + x] = uint8_t(std::clamp(a[size_t(y) * w * 4 + x], 0.f, 255.f));
}

SDL_Surface* LoadRGBA(const fs::path& p) {
  SDL_Surface* s = SDL_LoadPNG(p.string().c_str());
  if (!s) return nullptr;
  SDL_Surface* c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
  SDL_DestroySurface(s);
  return c;
}

void LoadArt(size_t i) {
  Art& a = g_art[i];
  // a version's own art (TxK's PC beta) when its files are there, else the game's
  std::string id = g_entries[i].art.empty() ? g_entries[i].id : g_entries[i].art;
  if (!std::filesystem::exists(g_dir / (id + ".png"))) id = g_entries[i].id;
  a.name = id;
  if (SDL_Surface* s = LoadRGBA(g_dir / (id + ".png"))) {
    a.cover = MakeTexture(s, SDL_BLENDMODE_BLEND);
    if (SDL_Surface* small = SDL_ScaleSurface(s, 45, 60, SDL_SCALEMODE_LINEAR)) {
      Blur(small, 3, 3);
      a.blur = MakeTexture(small, SDL_BLENDMODE_BLEND);
      SDL_DestroySurface(small);
    }
    SDL_DestroySurface(s);
  }
  if (SDL_Surface* s = LoadRGBA(g_dir / (id + "_logo.png"))) {
    a.logo = MakeTexture(s, SDL_BLENDMODE_BLEND);
    a.logo_w = float(s->w);
    a.logo_h = float(s->h);
    // the glow: the logo's alpha, padded, small, blurred, in white
    const int gw = 160, gh = std::max(8, int(160 * a.logo_h / a.logo_w)), pad = 24;
    if (SDL_Surface* small = SDL_ScaleSurface(s, gw, gh, SDL_SCALEMODE_LINEAR)) {
      SDL_Surface* g = SDL_CreateSurface(gw + 2 * pad, gh + 2 * pad, SDL_PIXELFORMAT_RGBA32);
      if (g) {
        SDL_FillSurfaceRect(g, nullptr, 0);
        SDL_Rect dst{pad, pad, gw, gh};
        SDL_SetSurfaceBlendMode(small, SDL_BLENDMODE_NONE);
        SDL_BlitSurface(small, nullptr, g, &dst);
        for (int y = 0; y < g->h; ++y) {
          uint8_t* row = static_cast<uint8_t*>(g->pixels) + y * g->pitch;
          for (int x = 0; x < g->w; ++x) row[x * 4] = row[x * 4 + 1] = row[x * 4 + 2] = 255;
        }
        Blur(g, 4, 3);
        a.logo_glow = MakeTexture(g, SDL_BLENDMODE_ADD);
        SDL_DestroySurface(g);
      }
      SDL_DestroySurface(small);
    }
    SDL_DestroySurface(s);
  }
}

// ---- drawing helpers ----
void SetDraw(Col c, float a, SDL_BlendMode mode = SDL_BLENDMODE_BLEND) {
  SDL_SetRenderDrawBlendMode(g_ren, mode);
  SDL_SetRenderDrawColorFloat(g_ren, c.r, c.g, c.b, a);
}
void Fill(float x, float y, float w, float h, Col c, float a, SDL_BlendMode mode = SDL_BLENDMODE_BLEND) {
  SetDraw(c, a, mode);
  const SDL_FRect r{x, y, w, h};
  SDL_RenderFillRect(g_ren, &r);
}
void Sprite(SDL_Texture* t, float x, float y, float w, float h, Col c, float a, double angle = 0.0,
            SDL_FlipMode flip = SDL_FLIP_NONE) {
  if (!t || a <= 0.f) return;
  SDL_SetTextureColorModFloat(t, c.r, c.g, c.b);
  SDL_SetTextureAlphaModFloat(t, std::min(a, 1.f));
  const SDL_FRect r{x, y, w, h};
  if (angle != 0.0 || flip != SDL_FLIP_NONE) SDL_RenderTextureRotated(g_ren, t, nullptr, &r, angle, nullptr, flip);
  else SDL_RenderTexture(g_ren, t, nullptr, &r);
}
void Dot(float x, float y, float size, Col c, float a) { Sprite(g_dot, x - size / 2, y - size / 2, size, size, c, a); }
// A soft line (additive): the beam profile across, `width` wide.
void Beam(float x0, float y0, float x1, float y1, float width, Col c, float a) {
  if (a <= 0.f) return;
  float dx = x1 - x0, dy = y1 - y0;
  const float len = std::sqrt(dx * dx + dy * dy);
  if (len < 1e-3f) return;
  const float nx = -dy / len * width / 2, ny = dx / len * width / 2;
  const SDL_FColor fc{c.r, c.g, c.b, std::min(a, 1.f)};
  const SDL_Vertex v[4] = {{{x0 + nx, y0 + ny}, fc, {0, 0}}, {{x1 + nx, y1 + ny}, fc, {1, 0}},
                           {{x0 - nx, y0 - ny}, fc, {0, 1}}, {{x1 - nx, y1 - ny}, fc, {1, 1}}};
  const int idx[6] = {0, 1, 2, 1, 3, 2};
  SDL_RenderGeometry(g_ren, g_beam, v, 4, idx, 6);
}
// A glowing line: a wide faint beam and a thin bright core.
void Glow(float x0, float y0, float x1, float y1, float width, Col c, float a, float glow = 4.f) {
  Beam(x0, y0, x1, y1, width * glow, c, a * 0.35f);
  Beam(x0, y0, x1, y1, width * 1.6f, {std::min(1.f, c.r * 0.5f + 0.5f), std::min(1.f, c.g * 0.5f + 0.5f),
                                      std::min(1.f, c.b * 0.5f + 0.5f)}, a);
}

// Pixel text (pixfont); unit = one font pixel.
float TextWidth(const std::string& s, float unit) { return pixfont::TextWidth(s, unit); }
void Text(const std::string& str, float x, float y, float unit, Col c, float a, int align = 0, float glow = 1.f) {
  pixfont::Text(g_ren, str, x, y, unit, {c.r, c.g, c.b}, a, align, glow);
}

// A unit that fits s into width (at most `size`).
float Fit(const std::string& s, float size, float width) {
  return std::min(size, width / std::max(1.f, float(s.size()) * 6.f));
}
// Words into lines of at most `cols` characters (from the Lightsynth launcher).
std::vector<std::string> Wrap(const std::string& s, size_t cols) {
  std::vector<std::string> out;
  std::string line, word;
  auto flush_word = [&] {
    if (word.empty()) return;
    if (!line.empty() && line.size() + 1 + word.size() > cols) {
      out.push_back(line);
      line.clear();
    }
    line += (line.empty() ? "" : " ") + word;
    word.clear();
  };
  for (char c : s) {
    if (c == ' ') flush_word();
    else word += c;
  }
  flush_word();
  if (!line.empty()) out.push_back(line);
  return out;
}

// ---- the controls row (issue #14) ----
// Small line icons, s = one icon unit, (x, y) = the top left of an 8-unit-tall box; IconWidth in units.
enum IconKind { kPerson, kPad, kKeyboard, kMouse, kOnline };
float IconWidth(IconKind k) { return k == kPerson ? 6.f : k == kPad ? 12.f : k == kKeyboard ? 13.f : k == kMouse ? 6.f : 8.f; }
void Icon(IconKind k, float x, float y, float s, Col c, float a) {
  const float lw = std::max(1.f, s * 0.28f);
  auto line = [&](float x0, float y0, float x1, float y1) { Glow(x + x0 * s, y + y0 * s, x + x1 * s, y + y1 * s, lw, c, a, 3); };
  auto loop = [&](std::initializer_list<SDL_FPoint> pts) {
    const SDL_FPoint* p = pts.begin();
    for (size_t i = 0; i < pts.size(); ++i) {
      const SDL_FPoint& q = p[(i + 1) % pts.size()];
      line(p[i].x, p[i].y, q.x, q.y);
    }
  };
  auto dot = [&](float x0, float y0, float w0, float h0) { Fill(x + x0 * s, y + y0 * s, w0 * s, h0 * s, c, a); };
  switch (k) {
    case kPerson:
      dot(2, 0, 2, 2);
      line(0.8f, 8, 1.4f, 3.4f);
      line(1.4f, 3.4f, 4.6f, 3.4f);
      line(4.6f, 3.4f, 5.2f, 8);
      break;
    case kPad:
      loop({{1, 2}, {11, 2}, {12, 6.5f}, {10.5f, 8}, {8.2f, 6.4f}, {3.8f, 6.4f}, {1.5f, 8}, {0, 6.5f}});
      dot(2.9f, 3.2f, 0.9f, 2.7f);
      dot(2.0f, 4.1f, 2.7f, 0.9f);
      dot(8.3f, 3.3f, 1.0f, 1.0f);
      dot(9.6f, 4.5f, 1.0f, 1.0f);
      break;
    case kKeyboard:
      loop({{0, 1.5f}, {13, 1.5f}, {13, 8}, {0, 8}});
      for (int r = 0; r < 2; ++r)
        for (int i = 0; i < 6; ++i) dot(1.2f + i * 1.85f + r * 0.6f, 2.7f + r * 1.6f, 1.1f, 0.9f);
      dot(3.5f, 6.0f, 6.0f, 0.9f);
      break;
    case kMouse:
      loop({{1, 1}, {5, 1}, {5.6f, 3}, {5.6f, 6.6f}, {4.4f, 8}, {1.6f, 8}, {0.4f, 6.6f}, {0.4f, 3}});
      line(0.4f, 3.6f, 5.6f, 3.6f);
      line(3, 1, 3, 3.6f);
      break;
    case kOnline: {
      const float cx = 4, cy = 4.5f, r = 3.5f;
      for (int i = 0; i < 16; ++i) {
        const float q0 = i / 16.f * 2 * kPi, q1 = (i + 1) / 16.f * 2 * kPi;
        line(cx + std::cos(q0) * r, cy + std::sin(q0) * r, cx + std::cos(q1) * r, cy + std::sin(q1) * r);
        line(cx + std::cos(q0) * r * 0.4f, cy + std::sin(q0) * r, cx + std::cos(q1) * r * 0.4f, cy + std::sin(q1) * r);
      }
      line(cx - r, cy, cx + r, cy);
      break;
    }
  }
}
// The row: icons with their labels, centred on (x, y), scaled to fit the width.
void ControlsRow(const Entry& e, float x, float y, float u, float max_w, Col icon_c, float a) {
  struct Item { std::vector<IconKind> icons; std::string label; };
  std::vector<Item> items;
  items.push_back({std::vector<IconKind>(size_t(std::max(1, e.players)), kPerson),
                   e.players < 2 ? "1 PLAYER" : e.together ? "2 PLAYERS AT ONCE" : "2 PLAYERS, TAKING TURNS"});
  items.push_back({{kPad}, "PAD"});
  items.push_back({{kKeyboard}, "KEYBOARD"});
  if (e.mouse) items.push_back({{kMouse}, "SPINNER / MOUSE"});
  if (e.online) items.push_back({{kOnline}, "ONLINE SCORES"});
  float s = u * 0.8f, lu = u * 0.62f;
  auto width = [&] {
    float t = 0;
    for (const Item& it : items) {
      for (IconKind k : it.icons) t += IconWidth(k) * s + s;
      t += s * 0.6f + TextWidth(it.label, lu) + s * 5;
    }
    return t - s * 5;
  };
  if (const float tw = width(); tw > max_w) s *= max_w / tw, lu *= max_w / tw;
  float cx = x - width() / 2;
  y -= 4 * s;
  const float ty = y + (8 * s - 7 * lu) / 2;
  for (const Item& it : items) {
    for (IconKind k : it.icons) {
      Icon(k, cx, y, s, icon_c, a);
      cx += IconWidth(k) * s + s;
    }
    cx += s * 0.6f;
    Text(it.label, cx, ty, lu, {200 / 255.f, 200 / 255.f, 215 / 255.f}, a * 0.9f, -1, 0.6f);
    cx += TextWidth(it.label, lu) + s * 5;
  }
}

// ---- backgrounds ----
float W() { return float(g_w); }
float H() { return float(g_h); }

void BgT81(float t, float a) {   // a slow vector web tube with one flipper
  Fill(0, 0, W(), H(), {0, 0, 8 / 255.f}, 0.86f * a);
  const float cx = W() / 2, cy = H() * 0.46f, rot = t * 0.04f, lw = std::max(1.f, H() / 700);
  const int n = 16;
  const Col blue{70 / 255.f, 110 / 255.f, 1.f};
  auto pt = [&](int i, float r) {
    const float q = rot + i / float(n) * 2 * kPi;
    return SDL_FPoint{cx + std::cos(q) * r, cy + std::sin(q) * r * 0.85f};
  };
  for (int i = 0; i < n; ++i) {
    for (float r : {H() * 0.62f, H() * 0.09f}) {
      const SDL_FPoint p = pt(i, r), q = pt(i + 1, r);
      Glow(p.x, p.y, q.x, q.y, lw, blue, 0.55f * a);
    }
    const SDL_FPoint p = pt(i, H() * 0.62f), q = pt(i, H() * 0.09f);
    Glow(p.x, p.y, q.x, q.y, lw, blue, 0.5f * a);
  }
  const int lane = int(t / 5) % n;
  const float z = std::fmod(t, 5.f) / 5.f, q = rot + (lane + 0.5f) / n * 2 * kPi, r = H() * (0.09f + 0.53f * z);
  const float fx = cx + std::cos(q) * r, fy = cy + std::sin(q) * r * 0.85f, s = H() * 0.008f * (0.4f + z * 2);
  const Col red{1, 60 / 255.f, 60 / 255.f};
  Glow(fx - s * 2, fy - s, fx + s * 2, fy + s, lw * 1.3f, red, 0.9f * a);
  Glow(fx - s * 2, fy + s, fx + s * 2, fy - s, lw * 1.3f, red, 0.9f * a);
}

void BgTxK(float t, float a) {   // drifting neon triangles, cool blue
  Fill(0, 0, W(), H(), {0, 4 / 255.f, 20 / 255.f}, 0.9f * a);
  Sprite(g_radial, W() / 2 - H(), H() * 0.45f - H(), 2 * H(), 2 * H(), {10 / 255.f, 60 / 255.f, 120 / 255.f}, 0.8f * a);
  const float cx = W() / 2, cy = H() * 0.47f;
  for (int i = 0; i < 9; ++i) {
    const float p = std::fmod(t * 0.03f + i / 9.f, 1.f), s = H() * (0.1f + p * 1.1f);
    const float al = 0.35f * std::sin(p * kPi) * a, lw = H() / 600 + p * H() / 300;
    SDL_FPoint v[3];
    for (int k = 0; k < 3; ++k) {
      const float q = -kPi / 2 + k * 2 * kPi / 3 + t * 0.02f;
      v[k] = {cx + std::cos(q) * s, cy + std::sin(q) * s};
    }
    for (int k = 0; k < 3; ++k) Glow(v[k].x, v[k].y, v[(k + 1) % 3].x, v[(k + 1) % 3].y, lw, {90 / 255.f, 200 / 255.f, 1}, al, 6);
  }
}

void BgT4K(float t, float a) {   // a glossy web tunnel with streaming particles
  Fill(0, 0, W(), H(), {8 / 255.f, 0, 24 / 255.f}, 0.85f * a);
  const float cx = W() / 2, cy = H() * 0.42f;
  for (int i = 0; i < 16; ++i) {
    const float q = i / 16.f * 2 * kPi + t * 0.05f;
    const Col c = Hsl(250 + 40 * std::sin(q * 2 + t), 0.9f, 0.6f);
    Glow(cx + std::cos(q) * H() * 0.05f, cy + std::sin(q) * H() * 0.05f, cx + std::cos(q) * W(), cy + std::sin(q) * W(),
         H() / 500, c, 0.35f * a);
  }
  for (int i = 0; i < 70; ++i) {
    const float q = i * 2.399f + t * 0.05f, z = std::fmod(i * 0.137f + t * 0.35f, 1.f), r = H() * 0.05f + z * z * W() * 0.7f;
    Dot(cx + std::cos(q) * r, cy + std::sin(q) * r, 3 + z * H() / 60, Hsl(float((i * 37) % 360), 1, 0.65f), 0.8f * z * a);
  }
}

void BgT2K(float t, float a) {   // Jaguar-era starfield warp and a rocking rainbow web
  Fill(0, 0, W(), H(), {0, 0, 0}, 0.8f * a);
  const float cx = W() / 2, cy = H() * 0.45f;
  for (int i = 0; i < 220; ++i) {
    const float q = i * 2.399f, z = std::fmod(i * 0.0917f + t * 0.55f, 1.f), r = z * z * W() * 0.8f;
    Beam(cx + std::cos(q) * r, cy + std::sin(q) * r * 0.8f, cx + std::cos(q) * r * 0.9f, cy + std::sin(q) * r * 0.8f * 0.9f,
         2 + z * 5, Hsl(t * 60 + i * 9, 1, 0.6f), z * a);
  }
  const float rk = std::sin(t * 0.6f) * 0.25f;
  for (int i = 0; i < 16; ++i) {
    const float q0 = i / 16.f * 2 * kPi + rk, q1 = (i + 1) / 16.f * 2 * kPi + rk;
    const Col c = Hsl(i * 22 + t * 90, 1, 0.55f);
    const float ax = cx + std::cos(q0) * H() * 0.07f, ay = cy + std::sin(q0) * H() * 0.07f;
    const float bx = cx + std::cos(q0) * H() * 0.75f, by = cy + std::sin(q0) * H() * 0.6f;
    const float ex = cx + std::cos(q1) * H() * 0.75f, ey = cy + std::sin(q1) * H() * 0.6f;
    Glow(ax, ay, bx, by, H() / 400, c, 0.45f * a);
    Glow(bx, by, ex, ey, H() / 400, c, 0.45f * a);
  }
}

// Feedback: the previous picture drawn into the other buffer zoomed, turned, faded (colour mod), then new sparks.
SDL_Texture* Feedback(Art& art, float zoom, float angle_deg, Col fade, const auto& sparks) {
  const int fw = 480, fh = std::max(120, int(480.f * g_h / std::max(1, g_w)));
  for (SDL_Texture*& t : art.fb) {
    float tw = 0, th = 0;
    if (t) SDL_GetTextureSize(t, &tw, &th);
    if (t && (int(tw) != fw || int(th) != fh)) { SDL_DestroyTexture(t); t = nullptr; }
    if (!t) {
      t = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, fw, fh);
      if (!t) {
        static bool told = false;
        if (!told) std::fprintf(stderr, "launcher: no feedback buffer (%s)\n", SDL_GetError());
        told = true;
        return nullptr;
      }
      SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
      art.fb_live = false;
    }
  }
  SDL_Texture* old_target = SDL_GetRenderTarget(g_ren);
  if (!art.fb_live) {
    for (SDL_Texture* t : art.fb) {
      SDL_SetRenderTarget(g_ren, t);
      SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
      SDL_RenderClear(g_ren);
    }
    art.fb_live = true;
  }
  SDL_Texture* src = art.fb[art.fb_cur];
  SDL_Texture* dst = art.fb[art.fb_cur ^ 1];
  SDL_SetRenderTarget(g_ren, dst);
  SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
  SDL_RenderClear(g_ren);
  SDL_SetTextureBlendMode(src, SDL_BLENDMODE_NONE);
  SDL_SetTextureColorModFloat(src, fade.r, fade.g, fade.b);
  SDL_SetTextureAlphaModFloat(src, 1.f);
  const SDL_FRect r{fw * (1 - zoom) / 2, fh * (1 - zoom) / 2, fw * zoom, fh * zoom};
  SDL_RenderTextureRotated(g_ren, src, nullptr, &r, angle_deg, nullptr, SDL_FLIP_NONE);
  SDL_SetTextureColorModFloat(src, 1, 1, 1);
  sparks(float(fw), float(fh));
  SDL_SetRenderTarget(g_ren, old_target);
  art.fb_cur ^= 1;
  return dst;
}

void BgT3K(Art& art, float t, float a, float dt) {   // Nuon psychedelia: a spinning zoom feedback fed by sparks
  const float k = std::clamp(dt * 60.f, 0.f, 3.f);   // steps scaled to 60 frames a second
  // (soft dots carry less light than the mockup's solid ones: bigger, drawn twice, a slower zoom and a longer fade)
  const float f = std::pow(0.955f, k);
  SDL_Texture* fb = Feedback(art, std::pow(1.028f, k), -0.8f * k, {f, f, f}, [&](float fw, float fh) {
    for (int i = 0; i < 6; ++i) {
      const float q = t * 1.3f + i * 1.0472f, r = fh * 0.34f;   // round the panel (the middle is behind it)
      const Col c = Hsl(t * 50 + i * 60, 1, 0.6f);
      Dot(fw / 2 + std::cos(q) * r, fh / 2 + std::sin(q) * r, 16, c, 1);
      Dot(fw / 2 + std::cos(q) * r, fh / 2 + std::sin(q) * r, 7, {1, 1, 1}, 0.8f);
    }
  });
  Fill(0, 0, W(), H(), {0, 0, 0}, 0.6f * a);
  if (fb) {
    static const bool debug = std::getenv("LAUNCHER_FB_DEBUG") != nullptr;   // the raw buffer, opaque (tests)
    SDL_SetTextureBlendMode(fb, debug ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_ADD);
    Sprite(fb, 0, 0, W(), H(), {1, 1, 1}, debug ? 1.f : 0.95f * a);
  }
}

void BgSG(Art& art, float t, float a, float dt) {   // Space Giraffe: beat-pulsed feedback bloom, rings on the beat
  const float k = std::clamp(dt * 60.f, 0.f, 3.f);
  const float beat = t * 126.f / 60.f, ph = beat - std::floor(beat), pulse = std::pow(1 - ph, 3.f);
  const float z = std::pow(1.02f + pulse * 0.05f, k);
  // a slow colour drift instead of the mockup's hue-rotate: the fade differs per channel, cycling
  const float f = std::pow(0.9f, k);
  const Col fade{f * (0.97f + 0.03f * std::sin(t * 0.9f)), f * (0.97f + 0.03f * std::sin(t * 1.3f + 2)),
                 f * (0.97f + 0.03f * std::sin(t * 1.1f + 4))};
  SDL_Texture* fb = Feedback(art, z, std::sin(t * 0.7f) * 1.2f * k, fade, [&](float fw, float fh) {
    if (ph < 0.08f) {   // a ring on the beat
      const Col c = Hsl(std::floor(beat) * 47, 1, 0.6f);
      for (int i = 0; i < 32; ++i) {
        const float q0 = i / 32.f * 2 * kPi, q1 = (i + 1) / 32.f * 2 * kPi;
        Beam(fw / 2 + std::cos(q0) * fw * 0.3f, fh * 0.45f + std::sin(q0) * fh * 0.36f, fw / 2 + std::cos(q1) * fw * 0.3f,
             fh * 0.45f + std::sin(q1) * fh * 0.36f, 7, c, 1);
      }
    }
    for (int i = 0; i < 12; ++i) {   // the giraffe's furry blobs
      const float q = t * 2 + i * 0.5236f, r = fh * (0.36f + 0.05f * std::sin(t * 3 + i));   // round the panel
      const Col c = i % 2 ? Col{120 / 255.f, 1, 120 / 255.f} : Col{1, 90 / 255.f, 200 / 255.f};
      Dot(fw / 2 + std::cos(q) * r * 1.3f, fh * 0.45f + std::sin(q) * r, 12 + pulse * 12, c, 0.7f + pulse * 0.3f);
    }
  });
  Fill(0, 0, W(), H(), {0, 0, 0}, 0.6f * a);
  if (fb) {
    SDL_SetTextureBlendMode(fb, SDL_BLENDMODE_ADD);
    Sprite(fb, 0, 0, W(), H(), {1, 1, 1}, a);
  }
  Fill(0, 0, W(), H(), {80 / 255.f, 1, 120 / 255.f}, 0.06f * pulse * a, SDL_BLENDMODE_ADD);   // the beat flashes
}

void BgMore(float t, float a) {   // Llamasoft's rainbow: soft colour bands drifting up, slowly cycling
  Fill(0, 0, W(), H(), {5 / 255.f, 3 / 255.f, 14 / 255.f}, 0.85f * a);
  const int n = 30;
  const float bh = H() / n;
  for (int i = 0; i <= n; ++i) {
    const float y = std::fmod(i * bh - t * H() * 0.015f + 100 * (H() + bh), H() + bh) - bh;
    const float al = 0.09f * a * (0.6f + 0.4f * std::sin(t * 0.7f + i * 0.45f));
    Fill(0, y, W(), bh * 0.5f, Hsl(i * 360.f / n + t * 18, 1, 0.5f), al, SDL_BLENDMODE_ADD);
  }
}

// TEMPEST JUKEBOX: a jukebox's neon tubes - arches of rainbow light rising from the bottom, and a row of level bars
// that move with the music (SetJukeboxLevel; still when nothing plays).
// The level bars along the bottom, moving with the music.
void JukeBars(float t, float a) {
  const float lit = 0.35f + 0.65f * g_juke_glow;
  const int bars = 32;
  const float bw = W() / bars;
  for (int i = 0; i < bars; ++i) {
    const float wob = 0.5f + 0.5f * std::sin(t * (2.1f + 0.37f * (i % 7)) + i * 1.7f);
    const float bh = H() * (0.02f + 0.16f * g_juke_glow * wob);
    Fill(i * bw + bw * 0.15f, H() - bh, bw * 0.7f, bh, Hsl(i * 360.f / bars + t * 20, 1, 0.55f), a * 0.35f * lit,
         SDL_BLENDMODE_ADD);
  }
}

// The jukebox's control glyphs, as a tape deck's (the mini player's controls, the jukebox page's buttons and key
// hints): s = their height (a letter's, 7 font pixels), (x, y) = the top left.
// DpadLR / DpadUD: a d-pad, its left and right (up and down) lit (a little taller than a letter).
enum class Gl { Prev, Next, Play, Pause, Stop, Shuffle, Repeat, RepeatOne, DpadLR, DpadUD };
float GlyphWidth(Gl g, float s) { return g >= Gl::DpadLR ? s * 1.7f : g >= Gl::Shuffle ? s * 1.5f : s * 1.3f; }
void Tri(float x0, float y0, float x1, float y1, float x2, float y2, Col c, float a) {
  const SDL_FColor fc{c.r, c.g, c.b, a};
  const SDL_Vertex v[3] = {{{x0, y0}, fc, {0, 0}}, {{x1, y1}, fc, {0, 0}}, {{x2, y2}, fc, {0, 0}}};
  SDL_RenderGeometry(g_ren, nullptr, v, 3, nullptr, 0);
}
void Glyph(Gl g, float x, float y, float s, Col c, float a) {
  const float ku = s / 7, pw = GlyphWidth(g, s), cx = x + pw / 2, cy = y + s / 2, r = s / 2;
  auto head = [&](float tx, float ty, float d) {   // an arrowhead, its tip at (tx, ty): pointing right (d 1) or left (-1)
    Tri(tx, ty, tx - d * ku * 2.6f, ty - ku * 1.8f, tx - d * ku * 2.6f, ty + ku * 1.8f, c, a);
  };
  switch (g) {
    case Gl::Prev: case Gl::Next: {   // |<< and >>|: a bar and two triangles
      const float d = g == Gl::Next ? 1.f : -1.f, h = r * 0.8f, tw = r * 0.75f, x0 = cx - d * tw;
      Tri(x0, cy - h, x0, cy + h, x0 + d * tw, cy, c, a);
      Tri(x0 + d * tw, cy - h, x0 + d * tw, cy + h, x0 + d * 2 * tw, cy, c, a);
      Fill(d > 0 ? cx + tw : cx - tw - ku * 1.4f, cy - h, ku * 1.4f, 2 * h, c, a);   // the bar at the far end
      break;
    }
    case Gl::Play: Tri(cx - r * 0.6f, cy - r * 0.8f, cx - r * 0.6f, cy + r * 0.8f, cx + r * 0.8f, cy, c, a); break;
    case Gl::Pause:
      Fill(cx - r * 0.6f, cy - r * 0.75f, r * 0.45f, r * 1.5f, c, a);
      Fill(cx + r * 0.15f, cy - r * 0.75f, r * 0.45f, r * 1.5f, c, a);
      break;
    case Gl::Stop: Fill(cx - r * 0.7f, cy - r * 0.7f, r * 1.4f, r * 1.4f, c, a); break;
    case Gl::Shuffle: {   // two crossing arrows
      const float l = x + ku, rr = x + pw - ku * 2.2f, t = cy - r * 0.55f, b = cy + r * 0.55f;
      Glow(l, b, rr, t, ku * 0.55f, c, a, 1.5f);
      Glow(l, t, rr, b, ku * 0.55f, c, a, 1.5f);
      head(rr + ku * 2.2f, t, 1);
      head(rr + ku * 2.2f, b, 1);
      break;
    }
    case Gl::Repeat: case Gl::RepeatOne: {   // a loop: right along the top, back along the bottom ("1": one track)
      const float l = x + ku * 0.6f, rr = x + pw - ku * 0.6f, t = cy - r * 0.7f, b = cy + r * 0.7f, lw = ku * 0.55f;
      const float il = l + ku * 1.3f, ir = rr - ku * 1.3f;   // the sides, inside the arrowheads
      Glow(il, b - ku * 1.8f, il, t, lw, c, a, 1.5f);
      Glow(il, t, rr - ku * 2.4f, t, lw, c, a, 1.5f);
      head(rr, t, 1);
      Glow(ir, t + ku * 1.8f, ir, b, lw, c, a, 1.5f);
      Glow(ir, b, l + ku * 2.4f, b, lw, c, a, 1.5f);
      head(l, b, -1);
      if (g == Gl::RepeatOne) Text("1", cx, cy - ku * 1.75f, ku * 0.5f, c, a, 0, 0.3f);
      break;
    }
    case Gl::DpadLR:
    case Gl::DpadUD: {   // a cross's outline, an arrow in each arm: the lit pair bright, the other faint
      const float R = s * 0.75f, w = R * 0.4f, lw = std::max(ku * 0.5f, 0.6f);
      const float px[12] = {-w, w, w, R, R, w, w, -w, -w, -R, -R, -w};
      const float py[12] = {-R, -R, -w, -w, w, w, R, R, w, w, -w, -w};
      for (int k = 0; k < 12; ++k)
        Glow(cx + px[k], cy + py[k], cx + px[(k + 1) % 12], cy + py[(k + 1) % 12], lw, c, a * 0.8f, 1.5f);
      const float t0 = R * 0.9f, t1 = R * 0.3f, hw = w * 0.7f;   // an arrow: its tip, its base, half its base
      const float lr = g == Gl::DpadLR ? a : a * 0.3f, ud = g == Gl::DpadUD ? a : a * 0.3f;
      Tri(cx - t0, cy, cx - t1, cy - hw, cx - t1, cy + hw, c, lr);
      Tri(cx + t0, cy, cx + t1, cy - hw, cx + t1, cy + hw, c, lr);
      Tri(cx, cy - t0, cx - hw, cy - t1, cx + hw, cy - t1, c, ud);
      Tri(cx, cy + t0, cx - hw, cy + t1, cx + hw, cy + t1, c, ud);
      break;
    }
  }
}
// A line of text with glyphs in it (a Bit with no text is its glyph), centred on cx; unit = the text's.
struct Bit {
  std::string text;
  Gl glyph = Gl::Play;
};
float BitsWidth(const std::vector<Bit>& bits, float unit) {
  float w = 0;
  for (const Bit& b : bits) w += b.text.empty() ? GlyphWidth(b.glyph, unit * 7) : TextWidth(b.text, unit);
  return w;
}
void Bits(const std::vector<Bit>& bits, float cx, float y, float unit, Col c, float a, float glow = 1.f) {
  float x = cx - BitsWidth(bits, unit) / 2;
  for (const Bit& b : bits) {
    if (b.text.empty()) Glyph(b.glyph, x, y, unit * 7, c, a);
    else Text(b.text, x, y, unit, c, a, -1, glow);
    x += b.text.empty() ? GlyphWidth(b.glyph, unit * 7) : TextWidth(b.text, unit);
  }
}
// Key hint rows: each row's groups spread over the same width (the widest row's), so the rows line up.
using KeyRow = std::vector<std::vector<Bit>>;
void KeyRows(const std::vector<KeyRow>& rows, float cx, float y, float dy, float size, float width, Col c, float a) {
  auto span = [&](const KeyRow& r, float unit) {
    float w = TextWidth("     ", unit) * float(r.size() - 1);
    for (const std::vector<Bit>& g : r) w += BitsWidth(g, unit);
    return w;
  };
  float widest = 0;
  for (const KeyRow& r : rows) widest = std::max(widest, span(r, 1));
  const float unit = std::min(size, width / std::max(1.f, widest)), full = widest * unit;
  for (const KeyRow& r : rows) {
    float used = 0;
    for (const std::vector<Bit>& g : r) used += BitsWidth(g, unit);
    const float gap = r.size() > 1 ? (full - used) / float(r.size() - 1) : 0;
    float x = r.size() > 1 ? cx - full / 2 : cx - used / 2;
    for (const std::vector<Bit>& g : r) {
      const float gw = BitsWidth(g, unit);
      Bits(g, x + gw / 2, y, unit, c, a);
      x += gw + gap;
    }
    y += dy;
  }
}
float FitBits(const std::vector<Bit>& bits, float size, float width) {
  return std::min(size, width / std::max(1.f, BitsWidth(bits, 1)));
}

// The small player in the top right corner of the other screens: the game, the track, a progress bar, the time.
void NowPlaying() {
  if (g_juke_show < 0.01f || g_juke_now.title.empty()) return;
  const float w = W(), h = H(), u = std::max(1.5f, h / 330.f) * 0.7f, a = g_juke_show;
  static const char* const names[4] = {"TEMPEST 2000", "TEMPEST 3000", "TxK", "TxK PC BETA"};
  const Col gc = StyleOf(kJukeGames[std::clamp(g_juke_now.game, 0, 3)]).accent, dim{0.7f, 0.72f, 0.8f};
  const Col jc = StyleOf("jukebox").accent;
  const std::string head = g_juke_now.stopped ? std::string("JUKEBOX - STOPPED")
                                                : std::string(g_juke_now.paused ? "II " : "JUKEBOX - ") +
                                                      names[std::clamp(g_juke_now.game, 0, 3)];
  char tm[40];
  const int p = int(g_juke_now.pos), l = int(g_juke_now.len);
  if (g_juke_now.stopped) std::snprintf(tm, sizeof tm, "-:--");
  else if (g_juke_now.len > 0) std::snprintf(tm, sizeof tm, "%d:%02d / %d:%02d", p / 60, p % 60, l / 60, l % 60);
  else std::snprintf(tm, sizeof tm, "%d:%02d", p / 60, p % 60);
  const float bw = std::min(w * 0.3f, std::max({TextWidth(head, u), TextWidth(g_juke_now.title, u), TextWidth(tm, u)}) + u * 12);
  const float bh = u * 37, bx = w - bw - h * 0.025f, by = h * 0.025f;
  Fill(bx, by, bw, bh, {3 / 255.f, 2 / 255.f, 10 / 255.f}, 0.75f * a);
  const float gl = std::max(1.f, h / 900);
  Glow(bx, by, bx + bw, by, gl, jc, 0.6f * a, 3);
  Glow(bx + bw, by, bx + bw, by + bh, gl, jc, 0.6f * a, 3);
  Glow(bx + bw, by + bh, bx, by + bh, gl, jc, 0.6f * a, 3);
  Glow(bx, by + bh, bx, by, gl, jc, 0.6f * a, 3);
  const float tx = bx + u * 6, tw = bw - u * 12;
  Text(head, tx, by + u * 5, Fit(head, u, tw), gc, a, -1, 0.8f);
  Text(g_juke_now.title, tx, by + u * 14, Fit(g_juke_now.title, u, tw), {1, 1, 1}, a, -1, 0.4f);
  const float py = by + u * 24;
  Fill(tx, py, tw, u * 1.5f, {1, 1, 1}, 0.12f * a);
  if (g_juke_now.len > 0 && !g_juke_now.stopped)
    Fill(tx, py, tw * float(std::clamp(g_juke_now.pos / g_juke_now.len, 0.0, 1.0)), u * 1.5f, gc, 0.9f * a);
  Text(tm, bx + bw - u * 6, py + u * 4, u * 0.8f, dim, 0.9f * a, 1, 0.2f);
  // its controls under it, small, as a tape deck's: LT |<<  >>| RT  [] or > RB  (shuffle) LB - the RB icon is what the
  // next press does; shuffle lit from behind while on (the picker and MORE LLAMASOFT: launcher.cpp juke_*)
  const Col kc{120 / 255.f, 200 / 255.f, 1};
  const float ku = u * 0.7f, s = ku * 7, ka = 0.85f * a;   // (s: an icon's size = a letter's height)
  struct Part { const char* text; Gl icon; };
  const Part parts[] = {{"LT", Gl::Play}, {nullptr, Gl::Prev}, {" ", Gl::Play}, {nullptr, Gl::Next}, {"RT", Gl::Play},
                        {"  ", Gl::Play}, {nullptr, g_juke_now.stopped ? Gl::Play : Gl::Stop}, {"RB", Gl::Play},
                        {"  ", Gl::Play}, {nullptr, Gl::Shuffle}, {"LB", Gl::Play}};
  auto width = [&](const Part& pt) { return pt.text ? TextWidth(pt.text, ku) : GlyphWidth(pt.icon, s); };
  float total = 0;
  for (const Part& pt : parts) total += width(pt);
  float x = bx + bw - total;
  const float y = by + bh + u * 3;
  for (const Part& pt : parts) {
    const float pw = width(pt);
    // lit from behind: shuffle while on, |<< / >>| while their trigger is held
    const bool lit = !pt.text && ((pt.icon == Gl::Shuffle && g_juke_now.shuffle) ||
                                  (pt.icon == Gl::Prev && g_juke_now.lt) || (pt.icon == Gl::Next && g_juke_now.rt));
    if (lit) {
      Fill(x - ku, y - ku * 1.5f, pw + ku * 2, s + ku * 3, kc, 0.35f * a);
      Sprite(g_radial, x - s * 0.5f, y - s * 0.5f, pw + s, s * 2, kc, 0.5f * a);
    }
    if (pt.text) Text(pt.text, x, y, ku, kc, ka, -1, 0.3f);
    else Glyph(pt.icon, x, y, s, lit ? Col{1, 1, 1} : kc, ka);
    x += pw;
  }
}

void BgJukebox(float t, float a) {
  Fill(0, 0, W(), H(), {8 / 255.f, 3 / 255.f, 16 / 255.f}, 0.85f * a);
  const float lit = 0.35f + 0.65f * g_juke_glow, lw = std::max(1.f, H() / 600);
  const float cx = W() / 2, cy = H() * 1.05f;
  for (int k = 0; k < 7; ++k) {   // the arches: half ellipses, a hue each, breathing
    const float rx = W() * (0.22f + 0.07f * k), ry = H() * (0.55f + 0.08f * k) * (1 + 0.02f * std::sin(t * 1.3f + k));
    const Col c = Hsl(k * 48.f + t * 10, 1, 0.55f);
    const int seg = 48;
    for (int j = 0; j < seg; ++j) {
      const float a0 = 3.14159f * j / seg, a1 = 3.14159f * (j + 1) / seg;
      Glow(cx - rx * std::cos(a0), cy - ry * std::sin(a0), cx - rx * std::cos(a1), cy - ry * std::sin(a1), lw * 1.5f, c,
           a * lit * 0.35f, 5);
    }
  }
  JukeBars(t, a);
}

void Background(size_t i, float t, float a, float dt) {
  const std::string& id = g_entries[i].id;
  if (id == "t81") BgT81(t, a);
  else if (id == "t2k") BgT2K(t, a);
  else if (id == "t3k") BgT3K(g_art[i], t, a, dt);
  else if (id == "sg") BgSG(g_art[i], t, a, dt);
  else if (id == "txk") BgTxK(t, a);
  else if (id == "more") BgMore(t, a);
  else if (id == "jukebox") BgJukebox(t, a);
  else BgT4K(t, a);
}

// The logo, animated in the game's flavour, fitted in bw x bh with its top at y, centred on x; returns its height.
float Logo(size_t i, float x, float y, float bw, float bh, float t, float alpha) {
  const Art& art = g_art[i];
  const Entry& e = g_entries[i];
  const Style& st = StyleOf(e.id);
  if (!art.logo) {   // no logo: the title in the system font, large
    Text(e.title, x, y + bh * 0.25f, bh / 12, st.accent, alpha, 0, 1.5f);
    return bh * 0.85f;
  }
  // (Tempest 1981's slanted logo fills less of its box: a little larger)
  const float boost = e.id == "t81" ? 1.35f : 1.f;
  const float k = std::min(bw / art.logo_w, bh * boost / art.logo_h);
  const float w = art.logo_w * k, h = art.logo_h * k;
  const float beat = t * 126.f / 60.f, pulse = std::pow(1 - (beat - std::floor(beat)), 3.f);
  float rot = 0, sc = 1, a = 1, glow = 0, dy = 0;
  Col gc = st.accent;
  if (e.id == "t81") glow = 0.35f + 0.1f * std::sin(t * 1.2f);
  else if (e.id == "t2k") { dy = std::sin(t * 2.4f) * bh * 0.04f; rot = std::sin(t * 1.2f) * 0.02f; glow = 0.4f; gc = {1, 0.47f, 0}; }
  else if (e.id == "t3k") { glow = 0.6f + 0.4f * std::sin(t * 3); gc = Hsl(t * 60, 1, 0.6f); }
  else if (e.id == "sg") { sc = 1 + pulse * 0.07f; rot = std::sin(t * 3.1f) * 0.035f; dy = -pulse * bh * 0.05f;
                           glow = 0.5f + pulse; gc = Hsl(t * 120, 1, 0.6f); }
  else if (e.id == "txk") { a = 0.88f + 0.12f * std::sin(t * 13) * std::sin(t * 7.3f); glow = 0.6f; }
  else { glow = 0.45f + 0.2f * std::sin(t * 2); sc = 1 + 0.01f * std::sin(t * 2); }
  const float cx = x, cy = y + h / 2 + dy, dw = w * sc, dh = h * sc;
  const double deg = rot * 180.0 / kPi;
  if (art.logo_glow && glow > 0) {   // the glow texture is padded: 24 px around a 160 px wide logo
    const float px = dw * 24 / 160.f * 1.6f, py = px;
    Sprite(art.logo_glow, cx - dw / 2 - px, cy - dh / 2 - py, dw + 2 * px, dh + 2 * py, gc, std::min(1.f, glow) * alpha * a, deg);
  }
  Sprite(art.logo, cx - dw / 2, cy - dh / 2, dw, dh, {1, 1, 1}, alpha * a, deg);
  return h;
}

}  // namespace

bool Init(SDL_Renderer* ren, const fs::path& art_dir) {
  g_ren = ren;
  g_dir = art_dir;
  if (!ren) return false;
  g_dot = AlphaTexture(64, 64, [](float x, float y) {
    const float d2 = (x - 0.5f) * (x - 0.5f) + (y - 0.5f) * (y - 0.5f);
    return std::exp(-d2 * 18.f);
  });
  g_beam = AlphaTexture(4, 64, [](float, float y) { return std::exp(-(y - 0.5f) * (y - 0.5f) * 22.f); });
  g_vignette = AlphaTexture(128, 128, [](float x, float y) {
    const float d = std::sqrt((x - 0.5f) * (x - 0.5f) + (y - 0.5f) * (y - 0.5f)) * 2;
    return 0.8f * std::clamp((d - 0.45f) / 0.75f, 0.f, 1.f);
  }, {0, 0, 0}, SDL_BLENDMODE_BLEND);
  g_radial = AlphaTexture(128, 128, [](float x, float y) {
    const float d = std::sqrt((x - 0.5f) * (x - 0.5f) + (y - 0.5f) * (y - 0.5f)) * 2;
    return std::clamp(1 - d, 0.f, 1.f);
  }, {1, 1, 1}, SDL_BLENDMODE_BLEND);
  if (SDL_Surface* m = LoadRGBA(g_dir / "jukebox_machine.png")) {
    g_juke_machine = MakeTexture(m, SDL_BLENDMODE_BLEND);
    g_juke_machine_aspect = float(m->w) / float(m->h);
    SDL_DestroySurface(m);
  }
  return true;
}

void Shutdown() {
  for (Art& a : g_art) {
    for (SDL_Texture* t : {a.cover, a.blur, a.logo, a.logo_glow, a.fb[0], a.fb[1]})
      if (t) SDL_DestroyTexture(t);
  }
  g_art.clear();
  for (SDL_Texture* t : g_more_art)
    if (t) SDL_DestroyTexture(t);
  g_more_art.clear();
  for (SDL_Texture* t : {g_dot, g_beam, g_vignette, g_radial, g_juke_machine})
    if (t) SDL_DestroyTexture(t);
  g_dot = g_beam = g_vignette = g_radial = g_juke_machine = nullptr;
  pixfont::Shutdown();
}

void SetEntries(const std::vector<Entry>& entries) {
  const bool reload = g_art.size() != entries.size() ||
                      !std::equal(entries.begin(), entries.end(), g_entries.begin(), g_entries.end(),
                                  [](const Entry& a, const Entry& b) { return a.id == b.id; });
  g_entries = entries;
  if (!reload) {   // the same games: an entry whose art changed (UP / DOWN on TxK) loads its art again
    for (size_t i = 0; i < entries.size(); ++i) {
      std::string want = entries[i].art.empty() ? entries[i].id : entries[i].art;
      if (!std::filesystem::exists(g_dir / (want + ".png"))) want = entries[i].id;
      if (want == g_art[i].name) continue;
      for (SDL_Texture* t : {g_art[i].cover, g_art[i].blur, g_art[i].logo, g_art[i].logo_glow, g_art[i].fb[0], g_art[i].fb[1]})
        if (t) SDL_DestroyTexture(t);
      g_art[i] = Art{};
      LoadArt(i);
    }
    return;
  }
  for (Art& a : g_art)
    for (SDL_Texture* t : {a.cover, a.blur, a.logo, a.logo_glow, a.fb[0], a.fb[1]})
      if (t) SDL_DestroyTexture(t);
  g_art.assign(entries.size(), Art{});
  for (size_t i = 0; i < entries.size(); ++i) LoadArt(i);
  g_fades.assign(entries.size(), 0.f);
}

void SetExtraHint(const std::string& hint) { g_extra_hint = hint; }
void SetMotion(float k) { g_motion = std::clamp(k, 0.f, 1.f); }

void StartWarp(int i) {
  g_warp = i;
  g_warp_t = 0.0;
}
bool Warping() { return g_warp >= 0; }

void Draw(SDL_Renderer* ren, int sel, double dt_in, const std::string& message) {
  if (g_entries.empty()) return;
  SDL_GetRenderOutputSize(ren, &g_w, &g_h);
  const float dt = float(std::min(dt_in, 0.05));
  const int n = int(g_entries.size());
  sel = std::clamp(sel, 0, n - 1);
  static bool first = true;
  if (first) {   // start on the selected one, no scroll in
    g_pos = float(sel);
    g_fades[sel] = 1.f;
    first = false;
  }
  g_time += dt * g_motion;
  // eased scroll
  g_pos += (sel - g_pos) * (1 - std::pow(0.0005f, dt));
  for (int i = 0; i < n; ++i) g_fades[i] += ((i == sel ? 1.f : 0.f) - g_fades[i]) * (1 - std::pow(0.0001f, dt));

  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
  SDL_RenderClear(ren);
  const float w = W(), h = H();

  // backdrop: the blurred covers, crossfaded, then each game's own motion
  for (int i = 0; i < n; ++i) {
    const float a = g_fades[i];
    if (a < 0.01f) {
      g_art[i].fb_live = false;
      continue;
    }
    if (g_art[i].blur) {
      const float s = std::max(w / 45.f, h / 60.f);
      Sprite(g_art[i].blur, (w - 45 * s) / 2, (h - 60 * s) / 2, 45 * s, 60 * s, {1, 1, 1}, a * 0.55f);
    }
    const float m = StyleOf(g_entries[i].id).motion;
    Background(size_t(i), float(g_time) * (0.25f + m), a * (0.5f + 0.5f * m), dt * g_motion);
  }
  Sprite(g_vignette, 0, 0, w, h, {1, 1, 1}, 1.f);
  if (g_juke_bars > 0.01f && g_entries[sel].id != "jukebox") JukeBars(float(g_time) * 0.6f, g_juke_bars);

  // panels, the far ones first
  const float ph = h * 0.54f, pw = ph * 0.75f, gap = pw * 0.18f, cy = h * 0.4f;
  std::vector<int> order(n);
  for (int i = 0; i < n; ++i) order[i] = i;
  std::sort(order.begin(), order.end(), [](int a, int b) { return std::fabs(a - g_pos) > std::fabs(b - g_pos); });
  for (int i : order) {
    const Art& art = g_art[i];
    const Entry& e = g_entries[i];
    const Col ac = StyleOf(e.id).accent;
    const float d = i - g_pos, ad = std::fabs(d), sc = 1 - std::min(ad, 2.f) * 0.2f;
    const float pwi = pw * sc, phi = ph * sc;
    const float x = w / 2 + d * (pw * 0.78f + gap) - pwi / 2 + (d > 0 ? 1 : d < 0 ? -1 : 0) * std::min(ad, 1.f) * pw * 0.08f;
    const float y = cy - phi / 2;
    if (x > w || x + pwi < 0) continue;
    const float focus = std::max(0.f, 1 - ad);
    Fill(x, y, pwi, phi, {0, 0, 0}, 1);
    if (art.cover) Sprite(art.cover, x, y, pwi, phi, {1, 1, 1}, 1);
    else Fill(x, y, pwi, phi, {0.13f, 0.13f, 0.13f}, 1);
    if (!e.ready) Fill(x, y, pwi, phi, {0, 0, 0}, 0.45f);   // can't start: greyed
    Fill(x, y, pwi, phi, {0, 0, 0}, std::min(0.65f, ad * 0.45f));
    const float lw = std::max(1.f, h / 600) * (1 + focus);
    const float ea = 0.35f + 0.6f * focus;
    Glow(x, y, x + pwi, y, lw, ac, ea, 3 + 5 * focus);
    Glow(x + pwi, y, x + pwi, y + phi, lw, ac, ea, 3 + 5 * focus);
    Glow(x + pwi, y + phi, x, y + phi, lw, ac, ea, 3 + 5 * focus);
    Glow(x, y + phi, x, y, lw, ac, ea, 3 + 5 * focus);
    // reflection: the cover's bottom third mirrored below it, fading out (vertex alpha: no dark box)
    if (art.cover) {
      const float ra = 0.2f * (0.4f + 0.6f * focus), rh = phi * 0.36f, v0 = 1.f - 0.36f;
      const SDL_FColor top{1, 1, 1, ra}, bot{1, 1, 1, 0};
      const SDL_Vertex v[4] = {{{x, y + phi}, top, {0, 1}}, {{x + pwi, y + phi}, top, {1, 1}},
                               {{x, y + phi + rh}, bot, {0, v0}}, {{x + pwi, y + phi + rh}, bot, {1, v0}}};
      const int idx[6] = {0, 1, 2, 1, 3, 2};
      SDL_SetTextureColorModFloat(art.cover, 1, 1, 1);
      SDL_SetTextureAlphaModFloat(art.cover, 1);
      SDL_RenderGeometry(g_ren, art.cover, v, 4, idx, 6);
    }
  }

  // the title and the info of the game in focus (fades in as the scroll settles)
  const Entry& e = g_entries[sel];
  const Col ac = StyleOf(e.id).accent;
  const float show = std::max(0.f, 1 - std::fabs(sel - g_pos) * 2.5f);
  const float m = StyleOf(e.id).motion;
  const float logo_top = cy + ph / 2 + h * 0.025f;
  // with setup help to show (a Steam game not set up) the logo is smaller and the maker line goes: room for the help
  const bool helping = !e.help.empty();
  const float logo_box = helping ? h * 0.06f : h * 0.11f;
  const float logo_h = Logo(size_t(sel), w / 2, logo_top, pw * 1.7f, logo_box, float(g_time) * (0.4f + m), show);
  const float u = std::max(1.5f, h / 330.f);
  float ty = logo_top + std::max(logo_h, logo_box) + h * 0.02f;   // under the logo, however tall it came out
  Text(e.line1, w / 2, ty, u, ac, show);
  ty += u * 11;
  if (!helping) {
    Text(e.line2, w / 2, ty, u * 0.8f, {180 / 255.f, 180 / 255.f, 200 / 255.f}, show * 0.8f);
    ty += u * 10;
  }
  if (!e.variant.empty()) {
    Text("^ " + e.variant + " v", w / 2, ty, u, {1, 1, 1}, show);
    ty += u * 11;
  }
  if (!e.status.empty() && !helping) {   // (the help says it, and the status line sat under the help's first line)
    Text(e.status, w / 2, ty, u * 0.9f, {1, 160 / 255.f, 60 / 255.f}, show);
    ty += u * 10;
  }
  // the setup help: each line scaled to fit the width, the block kept clear of the hint row at the bottom
  if (!e.help.empty()) {
    const float hu = u * 0.7f;
    ty = std::min(ty, h * 0.94f - float(e.help.size()) * hu * 11.f / 0.7f * 0.7f - u * 2);
    for (const std::string& line : e.help) {
      const float fit = std::min(hu, w * 0.94f / std::max(1.f, float(line.size()) * 6.f));
      Text(line, w / 2, ty, fit, {1, 190 / 255.f, 110 / 255.f}, show, 0, 0.6f);
      ty += hu * 11.f;
    }
  }
  if (!message.empty()) Text(message, w / 2, ty + u * 2, u * 0.8f, {1, 1, 0.3f}, 1);

  // header, position dots, hints
  // the header, with the owner's jokes over the two games that aren't called Tempest (crossfading as the scroll
  // settles on them)
  const char* header = e.id == "sg" ? "IT'S NOT TEMPEST!!" : e.id == "txk" ? "IT'S LEGALLY NOT TEMPEST!" : nullptr;
  if (header) {
    Text("TEMPEST COLLECTION", w / 2, h * 0.035f, u * 1.2f, {1, 80 / 255.f, 1}, 1 - show);
    Text(header, w / 2, h * 0.035f, u * 1.2f, {1, 80 / 255.f, 1}, show);
  } else {
    Text("TEMPEST COLLECTION", w / 2, h * 0.035f, u * 1.2f, {1, 80 / 255.f, 1}, 1);
  }
  for (int i = 0; i < n; ++i) {
    const float s = i == sel ? u * 2.4f : u * 1.4f;
    Fill(w / 2 + (i - (n - 1) / 2.f) * u * 7 - s / 2, h * 0.085f - s / 2, s, s,
         i == sel ? StyleOf(g_entries[i].id).accent : Col{1, 1, 1}, i == sel ? 1.f : 0.25f);
  }
  // players and controls (issue #14): between the position dots and the cover in focus
  if (e.players > 0) ControlsRow(e, w / 2, h * 0.109f, u, w * 0.9f, ac, show * 0.9f);
  std::string hints = e.variant.empty() ? "< >  CHOOSE     A  " + e.action
                                         : "< >  CHOOSE     ^ v  " + std::string(e.id == "sg" ? "FLAVOUR" : "VERSION") +
                                               "     A  " + e.action;
  if (!e.card.empty()) hints += "     X  INFO";
  if (!g_extra_hint.empty()) hints += "     " + g_extra_hint;
  hints += "     BACK  SETTINGS     B  QUIT";
  float hu = u * 0.8f;   // (smaller when the row is wider than the screen: the Deck's 16:10 with the PC beta's X hint)
  if (const float tw = TextWidth(hints, hu); tw > w * 0.96f) hu *= w * 0.96f / tw;
  Text(hints, w / 2, h - h * 0.04f, hu, {120 / 255.f, 200 / 255.f, 1}, 0.8f);
  NowPlaying();

  // the start warp: beams rushing out of the panel, then white
  if (g_warp >= 0) {
    g_warp_t += dt;
    const float k = float(std::min(1.0, g_warp_t / 0.7));
    const Col c = StyleOf(g_entries[g_warp].id).accent;
    for (int i = 0; i < 40; ++i) {
      const float q = i / 40.f * 2 * kPi, r0 = h * 0.4f * k, r1 = r0 + h * k * 1.2f;
      Beam(w / 2 + std::cos(q) * r0, cy + std::sin(q) * r0, w / 2 + std::cos(q) * r1, cy + std::sin(q) * r1, 4 + k * 14, c,
           0.7f * k);
    }
    Fill(0, 0, w, h, {1, 1, 1}, std::max(0.f, (k - 0.55f) / 0.45f));
    if (g_warp_t >= 0.75) g_warp = -1;
  }
}

void DrawPrompt(SDL_Renderer* ren, int i, const std::string& title, const std::vector<std::string>& lines,
                const std::string& buttons, float progress) {
  SDL_GetRenderOutputSize(ren, &g_w, &g_h);
  const float w = W(), h = H(), u = std::max(1.5f, h / 330.f);
  const Col ac = i >= 0 && i < int(g_entries.size()) ? StyleOf(g_entries[i].id).accent : Col{1, 80 / 255.f, 1};
  Fill(0, 0, w, h, {0, 0, 0}, 0.72f);
  const float pw = std::min(w * 0.9f, std::max(w * 0.6f, u * 6 * 62)), ph = h * 0.46f;
  const float x = (w - pw) / 2, y = (h - ph) / 2;
  Fill(x, y, pw, ph, {0.02f, 0.02f, 0.05f}, 0.94f);
  const float lw = std::max(1.f, h / 600) * 1.5f;
  Glow(x, y, x + pw, y, lw, ac, 0.9f, 6);
  Glow(x + pw, y, x + pw, y + ph, lw, ac, 0.9f, 6);
  Glow(x + pw, y + ph, x, y + ph, lw, ac, 0.9f, 6);
  Glow(x, y + ph, x, y, lw, ac, 0.9f, 6);
  // each line as big as fits the panel (up to the normal size)
  auto fit = [&](const std::string& s, float size) {
    return std::min(size, (pw - u * 16) / std::max(1.f, float(s.size()) * 6.f));
  };
  float ty = y + ph * 0.12f;
  Text(title, w / 2, ty, fit(title, u * 1.3f), ac, 1, 0, 1.2f);
  ty += u * 1.3f * 7 + u * 9;
  for (const std::string& line : lines) {
    Text(line, w / 2, ty, fit(line, u * 0.85f), {0.88f, 0.9f, 1.f}, 1, 0, 0.4f);
    ty += u * 0.85f * 11;
  }
  if (progress >= 0.f) {   // a bar with a glowing edge
    const float bw = pw * 0.7f, bh = u * 5, bx = (w - bw) / 2, by = y + ph * 0.66f;
    Fill(bx, by, bw, bh, {1, 1, 1}, 0.08f);
    Fill(bx, by, bw * std::clamp(progress, 0.f, 1.f), bh, ac, 0.85f);
    Glow(bx + bw * std::clamp(progress, 0.f, 1.f), by - u, bx + bw * std::clamp(progress, 0.f, 1.f), by + bh + u,
         lw, ac, 1.f, 5);
  }
  Text(buttons, w / 2, y + ph - u * 16, fit(buttons, u * 0.9f), {120 / 255.f, 200 / 255.f, 1}, 1);
}

void SetMore(const std::vector<MoreItem>& items, int first_ours) {
  for (SDL_Texture* t : g_more_art)
    if (t) SDL_DestroyTexture(t);
  g_more = items;
  g_more_ours = first_ours;
  g_more_art.assign(items.size(), nullptr);
  for (size_t i = 0; i < items.size(); ++i)
    if (SDL_Surface* s = LoadRGBA(g_dir / ("more_" + items[i].key + ".png"))) {
      g_more_art[i] = MakeTexture(s, SDL_BLENDMODE_BLEND);
      SDL_DestroySurface(s);
    }
  g_more_snap = true;
}

void DrawMore(SDL_Renderer* ren, int sel, double dt_in, const std::string& message) {
  if (g_more.empty()) return;
  SDL_GetRenderOutputSize(ren, &g_w, &g_h);
  const float dt = float(std::min(dt_in, 0.05));
  const float w = W(), h = H(), u = std::max(1.5f, h / 330.f);
  const Col ac = StyleOf("more").accent, magenta{1, 80 / 255.f, 1}, dim{0.7f, 0.72f, 0.8f};
  const int n = int(g_more.size());
  sel = std::clamp(sel, 0, n - 1);
  Fill(0, 0, w, h, {3 / 255.f, 2 / 255.f, 10 / 255.f}, 0.97f);
  if (g_juke_bars > 0.01f) JukeBars(float(g_time) * 0.6f, g_juke_bars);
  BgMore(float(g_time) * 0.6f, 0.6f);
  auto fit = [&](const std::string& s, float size, float width) {
    return std::min(size, width / std::max(1.f, float(s.size()) * 6.f));
  };
  // the heading
  const std::string h1 = "IF YOU LIKE THIS, YOU SHOULD TRY THESE", h2 = "OTHER EXCELLENT LLAMASOFT GAMES:";
  const float hu = fit(h1, u * 1.2f, w * 0.94f);
  Text(h1, w / 2, h * 0.04f, hu, magenta, 1, 0, 1.2f);
  Text(h2, w / 2, h * 0.04f + hu * 11, hu, magenta, 1, 0, 1.2f);
  // the rows: the wide picture, then the title, its line and (selected) what A does
  const float top = h * 0.04f + hu * 24, bottom = h * 0.9f, view = bottom - top;
  const float rh = std::min(h * 0.17f, view / 3.2f), ah = rh * 0.84f, aw = ah * 920.f / 430.f;
  const float cw = std::min(w * 0.94f, aw + u * 6 * 36), x0 = (w - cw) / 2, tx = x0 + aw + u * 8, tw = cw - aw - u * 10;
  const float label_h = u * 18;
  auto row_y = [&](int i) { return i * rh + (g_more_ours >= 0 && i >= g_more_ours ? label_h : 0.f); };
  const float total = row_y(n - 1) + rh;
  const float target = std::clamp(row_y(sel) + rh / 2 - view / 2, 0.f, std::max(0.f, total - view));
  if (g_more_snap) g_more_scroll = target, g_more_snap = false;
  g_more_scroll += (target - g_more_scroll) * (1 - std::pow(0.0005f, dt));
  const SDL_Rect clip{0, int(top), g_w, int(view)};
  SDL_SetRenderClipRect(ren, &clip);
  for (int i = 0; i < n; ++i) {
    const float y = top + row_y(i) - g_more_scroll;
    if (g_more_ours >= 0 && i == g_more_ours) {
      const std::string lab = "FREE ON GITHUB - OUR OTHER COLLECTIONS AND MORE";
      Text(lab, w / 2, y - label_h + u * 5, fit(lab, u * 0.95f, cw), {120 / 255.f, 200 / 255.f, 1}, 1, 0, 0.8f);
    }
    if (y > bottom || y + rh < top) continue;
    const MoreItem& m = g_more[i];
    const bool on = i == sel;
    const float ay = y + (rh - ah) / 2;
    if (on) {   // the selected row: a lit band with glowing edges
      Fill(x0 - u * 3, y + u, cw + u * 6, rh - u * 2, ac, 0.10f);
      const float lw = std::max(1.f, h / 600) * 1.5f, y0 = y + u, y1 = y + rh - u;
      Glow(x0 - u * 3, y0, x0 + cw + u * 3, y0, lw, ac, 0.9f, 6);
      Glow(x0 - u * 3, y1, x0 + cw + u * 3, y1, lw, ac, 0.9f, 6);
    }
    if (g_more_art[i]) Sprite(g_more_art[i], x0, ay, aw, ah, {1, 1, 1}, on ? 1.f : 0.7f);
    else Fill(x0, ay, aw, ah, {0.15f, 0.15f, 0.2f}, 1);
    const float tu = fit(m.title, u * 1.3f, tw);
    float ty = y + rh * 0.24f;
    Text(m.title, tx, ty, tu, on ? ac : Col{1, 1, 1}, on ? 1.f : 0.8f, -1, on ? 1.2f : 0.5f);
    ty += tu * 7 + u * 6;
    Text(m.line, tx, ty, fit(m.line, u * 0.85f, tw), dim, on ? 1.f : 0.7f, -1, 0.3f);
    ty += u * 0.85f * 7 + u * 6;
    if (on) Text("A  " + m.open, tx, ty, fit("A  " + m.open, u * 0.85f, tw), {120 / 255.f, 200 / 255.f, 1}, 1, -1, 0.5f);
  }
  SDL_SetRenderClipRect(ren, nullptr);
  if (!message.empty()) Text(message, w / 2, h - h * 0.075f, u * 0.8f, {1, 1, 0.3f}, 1);
  Text("^ v  CHOOSE     A  OPEN THE PAGE     B  BACK", w / 2, h - h * 0.04f, u * 0.8f, {120 / 255.f, 200 / 255.f, 1}, 0.8f);
  NowPlaying();
}

// (once a frame) the lights: quick to rise, slow to fall
void SetJukeboxLevel(float level) {
  g_juke_level = std::clamp(level, 0.f, 1.f);
  g_juke_glow += (g_juke_level - g_juke_glow) * (g_juke_level > g_juke_glow ? 0.5f : 0.06f);
  g_juke_show += ((g_juke_now.on ? 1.f : 0.f) - g_juke_show) * 0.08f;
  g_juke_bars += ((g_juke_now.on && !g_juke_now.stopped ? 1.f : 0.f) - g_juke_bars) * 0.08f;
}

void SetJukeboxNow(const JukeNow& now) { g_juke_now = now; }

void DrawJukebox(SDL_Renderer* ren, const JukeState& st, double dt_in) {
  SDL_GetRenderOutputSize(ren, &g_w, &g_h);
  const float dt = float(std::min(dt_in, 0.05));
  const float w = W(), h = H(), u = std::max(1.5f, h / 330.f);
  const Col ac = StyleOf("jukebox").accent, dim{0.7f, 0.72f, 0.8f}, hint{120 / 255.f, 200 / 255.f, 1};
  Fill(0, 0, w, h, {3 / 255.f, 2 / 255.f, 10 / 255.f}, 0.97f);
  BgJukebox(float(g_time) * 0.6f, 0.7f);
  // the machine on the left (when the screen is wide enough), its glow following the music
  float lx = w * 0.04f;
  const float mh = h * 0.8f, mw = mh * g_juke_machine_aspect;
  if (g_juke_machine && w > h * 1.1f) {
    const float mx = w * 0.04f, my = (h - mh) / 2;
    Sprite(g_radial, mx - mw * 0.35f, my - mh * 0.1f, mw * 1.7f, mh * 1.2f, ac, 0.15f + 0.45f * g_juke_glow);
    Sprite(g_juke_machine, mx, my, mw, mh, {1, 1, 1}, 1);
    lx = mx + mw + w * 0.04f;
  }
  const float lw = w - lx - w * 0.04f, cx = lx + lw / 2;
  // the heading and the quick buttons
  float y = h * 0.04f;
  const std::string h1 = "TEMPEST JUKEBOX";
  const float hu = Fit(h1, u * 2.2f, lw);
  Text(h1, cx, y, hu, ac, 1, 0, 1.4f);
  y += hu * 7 + u * 6;
  {
    const std::string labels[5] = {"ALL", "T2K", "T3K", "TxK", "TxK PC"};   // then shuffle, repeat (list / track)
    const Gl rep = st.repeat == 2 ? Gl::RepeatOne : Gl::Repeat;
    const bool on[7] = {st.only == -1, st.only == 0, st.only == 1, st.only == 2, st.only == 3, st.shuffle, st.repeat != 0};
    const float bu = std::min(u * 0.85f, lw / (7.f * 50));
    auto label_w = [&](int i) { return i < 5 ? TextWidth(labels[i], bu) : GlyphWidth(i == 5 ? Gl::Shuffle : rep, bu * 7); };
    float total = 0;
    for (int i = 0; i < 7; ++i) total += label_w(i) + bu * 10;
    float bx = cx - total / 2;
    for (int i = 0; i < 7; ++i) {
      const float tw = label_w(i), bwid = tw + bu * 8;
      const Col c = i >= 1 && i <= 4 ? StyleOf(kJukeGames[i - 1]).accent : i == 0 ? Col{1, 1, 1} : hint;
      if (on[i]) Fill(bx, y - bu * 2, bwid, bu * 11, c, 0.18f);
      const float gl = std::max(1.f, h / 900);
      Glow(bx, y - bu * 2, bx + bwid, y - bu * 2, gl, c, on[i] ? 0.9f : 0.25f, 4);
      Glow(bx, y + bu * 9, bx + bwid, y + bu * 9, gl, c, on[i] ? 0.9f : 0.25f, 4);
      if (i < 5) Text(labels[i], bx + bwid / 2, y, bu, c, on[i] ? 1.f : 0.45f, 0, on[i] ? 1.f : 0.3f);
      else Glyph(i == 5 ? Gl::Shuffle : rep, bx + (bwid - tw) / 2, y, bu * 7, c, on[i] ? 1.f : 0.45f);
      bx += bwid + bu * 2;
    }
    y += bu * 11 + u * 6;
  }
  // the list: each game's heading, then its tracks (or why it has none)
  struct Item { int kind; int game; int row; };   // kind 0 heading, 1 note, 2 track
  std::vector<Item> items;
  for (int g = 0; g < 4; ++g) {
    items.push_back({0, g, -1});
    bool any = false;
    for (int r = 0; r < int(st.rows.size()); ++r)
      if (st.rows[r].game == g) {
        items.push_back({2, g, r});
        any = true;
      }
    if (!any) items.push_back({1, g, -1});
  }
  const float top = y, bottom = h * 0.80f, view = bottom - top;
  const float ru = std::min(u * 0.95f, lw / (6.f * 44)), rh = ru * 11;
  float sel_y = 0, total = 0;
  for (const Item& it : items) {
    if (it.kind == 0 && total > 0) total += rh * 0.6f;
    if (it.kind == 2 && it.row == st.sel) sel_y = total;
    total += rh;
  }
  const float target = std::clamp(sel_y + rh / 2 - view / 2, 0.f, std::max(0.f, total - view));
  if (g_juke_snap) g_juke_scroll = target, g_juke_snap = false;
  g_juke_scroll += (target - g_juke_scroll) * (1 - std::pow(0.0005f, dt));
  const SDL_Rect clip{0, int(top), g_w, int(view)};
  SDL_SetRenderClipRect(ren, &clip);
  float ry = top - g_juke_scroll;
  bool first = true;
  for (const Item& it : items) {
    if (it.kind == 0 && !first) ry += rh * 0.6f;
    first = false;
    const Col gc = StyleOf(kJukeGames[it.game]).accent;
    if (ry + rh >= top && ry <= bottom) {
      if (it.kind == 0) {
        static const char* const names[4] = {"TEMPEST 2000 - 1994", "TEMPEST 3000 - 2000", "TxK - 2014",
                                             "TxK PC BETA - 2015"};
        Text(names[it.game], lx, ry + ru * 2, ru * 1.1f, gc, 1, -1, 1.0f);
        Glow(lx, ry + rh - ru, lx + lw, ry + rh - ru, std::max(1.f, h / 900), gc, 0.35f, 3);
      } else if (it.kind == 1) {
        const std::string& note = st.missing[it.game];
        Text(note.empty() ? "NO TRACKS FOUND" : note, lx + ru * 4, ry + ru * 2, Fit(note, ru * 0.8f, lw - ru * 4), dim, 0.8f, -1,
             0.2f);
      } else {
        const JukeRow& r = st.rows[size_t(it.row)];
        const bool on = it.row == st.sel, now = it.row == st.playing;
        if (on) {   // the cursor: a lit band
          Fill(lx - ru * 2, ry, lw + ru * 4, rh, gc, 0.12f);
          const float gl = std::max(1.f, h / 600) * 1.2f;
          Glow(lx - ru * 2, ry, lx + lw + ru * 2, ry, gl, gc, 0.8f, 5);
          Glow(lx - ru * 2, ry + rh, lx + lw + ru * 2, ry + rh, gl, gc, 0.8f, 5);
        }
        const float ty = ry + ru * 2;
        // the tick box
        const float bs = ru * 6, bx = lx + ru;
        const float gl = std::max(1.f, h / 900);
        Glow(bx, ty, bx + bs, ty, gl, gc, 0.7f, 2);
        Glow(bx + bs, ty, bx + bs, ty + bs, gl, gc, 0.7f, 2);
        Glow(bx + bs, ty + bs, bx, ty + bs, gl, gc, 0.7f, 2);
        Glow(bx, ty + bs, bx, ty, gl, gc, 0.7f, 2);
        if (r.in_list) Fill(bx + ru * 1.5f, ty + ru * 1.5f, bs - ru * 3, bs - ru * 3, gc, 0.9f);
        char num[8];
        std::snprintf(num, sizeof num, "%02d", r.number);
        const float nx = bx + bs + ru * 5;
        Text(num, nx, ty, ru, dim, r.in_list ? 0.9f : 0.4f, -1, 0.2f);
        const float tx = nx + ru * 6 * 3;
        const Col tc = now ? gc : Col{1, 1, 1};
        char len[24] = "";
        if (r.length >= 0) std::snprintf(len, sizeof len, " (%d:%02d)", int(r.length) / 60, int(r.length) % 60);
        const float tu = Fit(r.title + len, ru, lw - (tx - lx) - ru * 8);
        Text(r.title, tx, ty, tu, tc, r.in_list || on ? 1.f : 0.45f, -1, now ? 1.2f : on ? 0.6f : 0.2f);
        if (*len) Text(len, tx + TextWidth(r.title, tu), ty, tu, dim, r.in_list || on ? 0.8f : 0.35f, -1, 0.2f);
        if (now) {   // the playing row: a pulsing marker at the right
          const float pulse = st.paused ? 0.5f : 0.6f + 0.4f * std::sin(float(g_time) * 6);
          const Gl g = st.paused ? Gl::Pause : Gl::Play;
          Glyph(g, lx + lw - GlyphWidth(g, ru * 7), ty, ru * 7, gc, pulse);
        }
      }
    }
    ry += rh;
  }
  SDL_SetRenderClipRect(ren, nullptr);
  // now playing: the title, a progress bar, the time
  {
    const float by = h * 0.82f;
    std::vector<Bit> what = {{"NOTHING PLAYING - A PLAYS THE TRACK UNDER THE CURSOR"}};
    Col c = dim;
    if (st.playing >= 0 && st.playing < int(st.rows.size())) {
      static const char* const names[4] = {"TEMPEST 2000", "TEMPEST 3000", "TxK", "TxK PC BETA"};
      const JukeRow& r = st.rows[size_t(st.playing)];
      what = {{"", st.paused ? Gl::Pause : Gl::Play}, {std::string("  ") + names[r.game] + " - " + r.title}};
      c = StyleOf(kJukeGames[r.game]).accent;
    }
    Bits(what, cx, by, FitBits(what, u * 0.95f, lw), c, 1, 0.8f);
    const float py = by + u * 11, pw = lw * 0.8f, px = cx - pw / 2;
    Fill(px, py, pw, u * 2, {1, 1, 1}, 0.12f);
    if (st.playing >= 0 && st.len > 0) Fill(px, py, pw * float(std::clamp(st.pos / st.len, 0.0, 1.0)), u * 2, c, 0.9f);
    if (st.playing >= 0) {
      char tm[48];
      const int p = int(st.pos);
      if (st.len > 0) std::snprintf(tm, sizeof tm, "%d:%02d / %d:%02d", p / 60, p % 60, int(st.len) / 60, int(st.len) % 60);
      else std::snprintf(tm, sizeof tm, "%d:%02d", p / 60, p % 60);
      Text(tm, cx, py + u * 5, u * 0.7f, dim, 0.9f, 0, 0.3f);
    }
  }
  if (!st.message.empty()) Text(st.message, w / 2, h - h * 0.085f, Fit(st.message, u * 0.8f, w * 0.94f), {1, 1, 0.3f}, 1);
  const Gl start = st.playing >= 0 && !st.paused ? Gl::Pause : Gl::Play;   // (what START does now)
  // playback, then the list
  const KeyRow play = {{{"START  "}, {"", start}},
                       {{"", Gl::DpadLR}, {"  "}, {"", Gl::Prev}, {" "}, {"", Gl::Next}},
                       {{"", Gl::DpadUD}, {"  VOLUME " + (st.volume ? std::to_string(st.volume) + "%" : std::string("OFF"))}},
                       {{"LT  "}, {"", Gl::Shuffle}},
                       {{"RT  "}, {"", Gl::Repeat}}};
  KeyRow list = {{{"A  JUMP TO TRACK"}}, {{"X  IN / OUT"}}, {{"LB RB  GAME FILTER"}}, {{"HOLD START  RESET"}},
                 {{"B  BACK"}}};
  if (st.can_prepare) list.push_back({{"Y  DECRYPT TxK'S MUSIC"}});
  KeyRows({play, list}, w / 2, h - h * 0.055f, h * 0.025f, u * 0.75f, w * 0.96f, hint, 0.8f);
}

void DrawStarting(SDL_Renderer* ren, int i, const std::string& text) {
  SDL_GetRenderOutputSize(ren, &g_w, &g_h);
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
  SDL_RenderClear(ren);
  const float w = W(), h = H(), u = std::max(1.5f, h / 330.f);
  if (i >= 0 && i < int(g_entries.size())) {
    Logo(size_t(i), w / 2, h * 0.36f, w * 0.5f, h * 0.16f, 0.f, 1.f);
    Text(text, w / 2, h * 0.6f, u, StyleOf(g_entries[i].id).accent, 1);
  } else {
    Text(text, w / 2, h / 2, u, {1, 1, 0.3f}, 1);
  }
}

// The INFO card (issue #30; the Lightsynth launcher's history card, ported): a panel in the game's colour over the
// dimmed picker, its cover beside the text when there is room.
int DrawCard(SDL_Renderer* ren, int i, int scroll) {
  SDL_GetRenderOutputSize(ren, &g_w, &g_h);
  if (i < 0 || i >= int(g_entries.size())) return 0;
  const Entry& e = g_entries[i];
  const float w = W(), h = H(), u = std::max(1.5f, h / 330.f);
  const Col ac = StyleOf(e.id).accent;
  Fill(0, 0, w, h, {0, 0, 0}, 0.75f);
  const float pw = std::min(w * 0.92f, std::max(w * 0.6f, u * 6 * 80)), ph = h * 0.86f;
  const float x = (w - pw) / 2, y = (h - ph) / 2;
  Fill(x, y, pw, ph, {0.02f, 0.02f, 0.05f}, 0.95f);
  const float lw = std::max(1.f, h / 600) * 1.5f;
  Glow(x, y, x + pw, y, lw, ac, 0.9f, 6);
  Glow(x + pw, y, x + pw, y + ph, lw, ac, 0.9f, 6);
  Glow(x + pw, y + ph, x, y + ph, lw, ac, 0.9f, 6);
  Glow(x, y + ph, x, y, lw, ac, 0.9f, 6);
  const Art& art = g_art[i];
  float tx = x + u * 10, tw = pw - u * 20;
  if (art.cover && pw > h * 0.9f) {
    const float ch = ph * 0.5f, cw = ch * 0.75f;
    Sprite(art.cover, x + u * 10, y + ph * 0.18f, cw, ch, {1, 1, 1}, 1);
    tx += cw + u * 10;
    tw -= cw + u * 10;
  }
  float ty = y + u * 9;
  const std::string title = e.variant.empty() ? e.title : e.title + " - " + e.variant;
  const float tu = Fit(title, u * 1.6f, pw - u * 20);
  Text(title, w / 2, ty, tu, ac, 1, 0, 1.2f);
  ty += tu * 7 + u * 5;
  const std::string sub = e.line1 + "  -  " + e.line2;
  Text(sub, w / 2, ty, Fit(sub, u * 0.9f, pw - u * 20), {0.75f, 0.75f, 0.85f}, 1, 0, 0.4f);
  ty += u * 15;
  // the text: wrapped to the width, a blank line between paragraphs, headings in the game's colour, scrolled
  const float bu = std::max(1.2f, std::min(u * 0.8f, tw / (6.f * 48)));   // at least ~48 characters a line
  const size_t cols = size_t(std::max(20.f, tw / (bu * 6)));
  struct Line { std::string text; bool head; };
  std::vector<Line> lines;
  for (const std::string& p : e.card) {
    if (!p.empty() && p[0] == '#') {
      if (!lines.empty()) lines.push_back({"", false});
      lines.push_back({p.substr(p.find_first_not_of("# ")), true});
      continue;
    }
    const bool tight = !p.empty() && p[0] == '|';
    if (!lines.empty() && !tight && !lines.back().head) lines.push_back({"", false});
    bool first = true;
    for (std::string& l : Wrap(tight ? p.substr(1) : p, tight ? cols - 2 : cols)) {
      lines.push_back({(tight && !first ? "  " : "") + l, false});
      first = false;
    }
  }
  const float lh = bu * 11, bottom = y + ph - u * 20;
  const int fit = std::max(1, int((bottom - ty) / lh));
  scroll = std::clamp(scroll, 0, std::max(0, int(lines.size()) - fit));
  for (int k = scroll; k < int(lines.size()) && k < scroll + fit; ++k) {
    const Line& l = lines[size_t(k)];
    if (l.head) Text(l.text, tx, ty + (k - scroll) * lh, bu, ac, 1, -1, 0.8f);
    else Text(l.text, tx, ty + (k - scroll) * lh, bu, {0.9f, 0.92f, 1.f}, 1, -1, 0.3f);
  }
  const bool more = int(lines.size()) > fit;
  std::string hint = more ? "^ v  SCROLL     A  " + e.action : "A  " + e.action;
  if (!e.link_hint.empty()) hint += "     " + e.link_hint;
  hint += "     X / B  CLOSE";
  Text(hint, w / 2, y + ph - u * 12, Fit(hint, u * 0.9f, pw - u * 20), {120 / 255.f, 200 / 255.f, 1}, 1);
  return scroll;
}

}  // namespace lview
