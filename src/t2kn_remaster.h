// t2kn_remaster.h - our remaster renderer (remaster.cpp) on Frogacuda's native Tempest 2000 (2026-12-08): the
// third Graphics choice. The runtime runs its Original graphics; every GPU program it submits goes to the
// remaster capture first (GameMemory::gpu_capture: captured draws are not run - we draw them), and each vertical
// blank's scan of the displayed buffer publishes that buffer's captured draws (remaster::AfterFrame). The window
// then draws as the emulated t2k.exe does: our layer, the picture over it (black see-through), the HUD at the
// corners. See NOTES.md "Native T2K: our remaster renderer".
#pragma once
#include <cstdint>

namespace tempest2000 { class GameMemory; }

namespace t2kn_remaster {

// Starts / stops the capture on this memory (the runtime's own, never a drawing copy).
void Attach(tempest2000::GameMemory& m);
void Detach(tempest2000::GameMemory& m);
bool Attached();

// The runtime's before_scan / after_scan. hud_layer: the HUD rows are drawn at the window's corners (left out of
// the picture); the play buffers are left out while our feedback (the melts) shows.
void BeforeScan(tempest2000::GameMemory& m, bool hud_layer);
void AfterScan(tempest2000::GameMemory& m);

// The game's state for the window (t2k.cpp's HudShown / HudRows / Demo on the native memory).
bool HudShown(const tempest2000::GameMemory& m);
int HudRows(const tempest2000::GameMemory& m);
bool Demo(const tempest2000::GameMemory& m);

}  // namespace t2kn_remaster
