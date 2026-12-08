// t2kn_view.h - the window of native T2K's remaster graphics (2026-12-08): what the emulated t2k.exe draws each
// present (main.cpp), on the native picture: our layer (remaster::Draw, or the native scar feedback), the game's
// picture over it (black see-through, sharp bilinear), the HUD strip at the window's top corners, then the CRT.
#pragma once
#include <SDL3/SDL.h>

#include <cstdint>
#include <vector>

namespace t2kn_view {

struct Frame {
  const std::vector<uint32_t>* argb = nullptr;   // the picture, 0xAARRGGBB (black = 0: see-through)
  unsigned width = 0, height = 0;
  bool changed = true;           // a new picture since the last call
  double t = 1;                  // remaster blend: 0 = the frame before, 1 = the latest
  bool hud_layer = false;        // the HUD rows left out of the picture: draw them at the corners
  int hud_rows = 48;
  bool paused = false;           // (menu open) no blending of the feedback steps
};

// Draws into the window (the current render target must be the window). Leaves the target set to the window.
void Draw(SDL_Renderer* ren, const Frame& f);
// The picture's place in the window (4:3, centred), as Draw used it.
SDL_FRect PictureRect(int ww, int wh);

}  // namespace t2kn_view
