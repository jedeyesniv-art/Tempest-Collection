#pragma once
// Where the collection's files are (MACOS.md "The .app"). Beside the programs (Windows, a Mac build folder) all three
// are the program's folder. In the Mac's Tempest Collection.app: the programs and cores in Contents/MacOS, the art in
// Contents/Resources (SDL's base path there), and the player's own files (game/, userdata/, system/, vita_firmware/)
// in ~/Library/Application Support/Tempest Collection/, which replacing the .app leaves alone. TEMPEST_DATA=<folder>
// puts those elsewhere (tests).
#include <SDL3/SDL_filesystem.h>

#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace apppaths {
namespace fs = std::filesystem;

inline fs::path Base() {
  const char* b = SDL_GetBasePath();
  // (SDL gives UTF-8: fs::path(char*) would read it in the Windows code page; char8_t = u8path without its warning)
  return fs::path(reinterpret_cast<const char8_t*>(b ? b : ""));
}

// The .app's Contents/ folder when the program runs from one, else empty.
inline fs::path BundleContents() {
#ifdef __APPLE__
  fs::path res = Base();
  if (!res.has_filename()) res = res.parent_path();   // (".../Resources/")
  if (res.filename() == "Resources" && res.parent_path().filename() == "Contents" &&
      res.parent_path().parent_path().extension() == ".app")
    return res.parent_path();
#endif
  return {};
}

// The programs and the cores.
inline fs::path Programs() {
  const fs::path c = BundleContents();
  return c.empty() ? Base() : c / "MacOS";
}

// The art and sounds.
inline fs::path Resources() { return Base(); }

// The player's files: game/, userdata/, system/, vita_firmware/ (made, with game/, on first use in the .app).
inline fs::path Data() {
  static const fs::path data = [] {
    fs::path d;
    if (const char* over = std::getenv("TEMPEST_DATA"); over && *over) d = over;
    else if (const char* home = std::getenv("HOME"); home && *home && !BundleContents().empty())
      d = fs::path(home) / "Library" / "Application Support" / "Tempest Collection";
    else return Base();
    std::error_code ec;
    fs::create_directories(d / "game", ec);
    return d;
  }();
  return data;
}

}  // namespace apppaths
