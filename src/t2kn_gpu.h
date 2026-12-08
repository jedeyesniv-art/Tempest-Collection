// t2kn_gpu.h - native Tempest 2000's hi-res pages on SDL's GPU renderer (Direct3D 12 / Vulkan), 2026-12-08: a second
// implementation of Frogacuda's TriangleRasterizer (his is app/triangle_gpu.h on Direct3D 11, untouched). His game
// code hands it the same resolution-free primitives (PhotonField: stars, beams, triangles, each with a DrawRole) and
// it draws them into a page per Jaguar framebuffer; scan_pages builds the picture cell by cell as his does.
// HOW they are drawn is a Style: Style::frogacuda = his look (the baseline, checked against his CPU pictures);
// Style::remaster = ours (filled web, soft particles, glows ... by role; PLAN.md "Native T2K: our look").
// Everything goes through the SDL_Renderer (render targets, geometry, GPU render states with our fragment shaders),
// so it stays in order with the window's own drawing. Its FeedbackShader (Feedback()) warps pictures for the melts
// on the GPU too (shader t2kn_feedback: his compute shader as a fragment shader; his engine uses it for the
// title - the failfade, Game Over and in-play scars are his CPU code at the Jaguar's resolution). Not drawn here yet (his code
// falls back to the CPU): the heated claw blade, the enemy shot sprite, the bonus ground plane, the menu warp.
#pragma once
#include <SDL3/SDL.h>

#include <memory>
#include <string>

#include "feedback_pass.h"
#include "native_buffers.h"

namespace t2kn_gpu {

enum class Style { frogacuda, remaster };

// Style::remaster's fine-tuning: the Remaster menu's settings (as t2k.exe's renderer; sizes in original pixels).
struct Look {
  float line_width = 1.5f;     // remaster_line_width: web and wireframes (thin vectors 0.6 of it)
  float particle = 1.4f;       // remaster_particle_size
  float spawn = 2.5f;          // remaster_spawn_size
  float bolt_width = 2.0f;     // remaster_bolt_width (0 = thin)
  bool bolt_glow = true;       // remaster_bolt_glow
  float shot_glow = 0.5f;      // remaster_shot_glow
  float shot_size = 0.5f;      // remaster_shot_size: enemy bullets grown by this
  float pup_floor = 0.7f;      // remaster_pup_floor: power-ups at least this bright
  float pup_glow = 1.0f;       // remaster_pup_glow
  // Layers (step 3): the light-giving kinds (vectors, stars, particles, lightning, glows) also drawn into a light
  // layer, scanned into a picture of their own (LightTexture) - the CRT++ trails grow from it alone.
  bool light_layer = false;
};

// Null if the renderer can't run our shaders (not SDL's GPU renderer).
std::unique_ptr<tempest2000::TriangleRasterizer> Create(SDL_Renderer* renderer);
void SetStyle(tempest2000::TriangleRasterizer&, Style, const Look& = {});
// Its feedback pass (Melt-O-Vision, the title's history: his FeedbackShader on the same renderer), or null.
tempest2000::FeedbackShader* Feedback(tempest2000::TriangleRasterizer&);
// Tests (T2KN_FRAMETIMES): ms per kind of call since the last call (" draw 1.2 read 30.0"; small ones left out).
std::string TakeTimes();
// A picture this rasterizer's scan_pages made: its texture (valid while the picture lives), else null.
SDL_Texture* PictureTexture(const tempest2000::RasterPicture&);
// Its light layer (Look::light_layer), else null.
SDL_Texture* LightTexture(const tempest2000::RasterPicture&);

}  // namespace t2kn_gpu
