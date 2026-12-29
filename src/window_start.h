// window_start.h - a game's window at start: fullscreen or not (its own setting, else the launcher's state), and on
// the Mac made the key window.
#pragma once
#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "settings.h"

namespace winstart {

// The game's own "fullscreen" when its settings file has one; else the launcher's state (it sets
// TEMPEST_LAUNCHER_FULLSCREEN for the games it starts); else `otherwise` (native T2K alone: windowed, as before).
inline bool WantFullscreen(bool otherwise = true) {
  const std::string v = settings::Str("fullscreen", "");
  if (!v.empty()) return std::atof(v.c_str()) != 0;
  if (const char* l = std::getenv("TEMPEST_LAUNCHER_FULLSCREEN")) return std::atoi(l) != 0;
  return otherwise;
}

// Before SDL_Init (every program of the collection, the launcher too). Mac: fullscreen as a borderless window over
// the screen, not a fullscreen Space. A game started from the launcher (itself in a fullscreen Space) asked for its
// Space before it was the active app and macOS dropped the move, again when asked at the first focus (owner,
// 2026-12-28: t3k windowed with "window: fullscreen at the first focus: on" in its log). No Space: no slide either,
// launcher <-> game is instant.
inline void Prepare() {
#ifdef __APPLE__
  SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "0");
#endif
}

inline bool& Pending() {
  static bool pending = false;
  return pending;
}

// The window to fullscreen (on) or as it is. Mac (MACOS.md): started by the launcher the game is not the active app
// yet, and macOS may drop its move to a fullscreen space (the owner, 2026-12-28: games came up windowed with
// fullscreen = 1), and without a raise its window got no keyboard / pad until a click. So: raised first, fullscreen,
// the move waited for, raised again; if it still is not fullscreen, OnEvent tries again when the window first gets
// the focus.
inline void Start(SDL_Window* w, bool on) {
  if (!w) return;
#ifdef __APPLE__
  SDL_RaiseWindow(w);
#endif
  if (on) SDL_SetWindowFullscreen(w, true);
#ifdef __APPLE__
  SDL_SyncWindow(w);
  SDL_RaiseWindow(w);
  Pending() = on && (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN) == 0;
  if (on) std::fprintf(stderr, "window: fullscreen %s\n", Pending() ? "not taken yet: again at the first focus" : "on");
#endif
}

// Every event (Mac): the first focus after a fullscreen start that did not take.
inline void OnEvent(SDL_Window* w, const SDL_Event& e) {
#ifdef __APPLE__
  if (Pending() && w && e.type == SDL_EVENT_WINDOW_FOCUS_GAINED && e.window.windowID == SDL_GetWindowID(w)) {
    Pending() = false;
    SDL_SetWindowFullscreen(w, false);   // (SDL still holds the first request: asking again alone does nothing)
    const bool ok = SDL_SetWindowFullscreen(w, true);
    std::fprintf(stderr, "window: fullscreen at the first focus: %s\n", ok ? "on" : SDL_GetError());
  }
#else
  (void)w;
  (void)e;
#endif
}

}  // namespace winstart
