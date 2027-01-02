// lr_vulkan.h - (MACOS.md) lr_host's Vulkan frontend for a core asking for RETRO_HW_CONTEXT_VULKAN (the Vita3K core on
// macOS, which has no OpenGL 4.4): MoltenVK (libMoltenVK.dylib beside the program, else Homebrew's) loaded at run time,
// an instance, the core's own device through its context negotiation interface, libretro's Vulkan interface with one
// sync index, and each picture the core hands over copied into memory as XRGB8888. Built where LR_VULKAN is defined.
// The Vulkan types stay out of this header: lr_host passes the libretro structs as void*.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace lrvk {
// negotiation: the core's retro_hw_render_context_negotiation_interface_vulkan (nullptr = none, which fails: we never
// make the device ourselves). Call after retro_load_game, before the core's context_reset.
bool Create(const void* negotiation, std::string* err);
// The retro_hw_render_interface_vulkan the core asks for (GET_HW_RENDER_INTERFACE); nullptr before Create.
const void* Interface();
// The image of the last set_image, width x height, into out (XRGB8888, top row first). wait_ns / copy_ns: the GPU
// copy and its wait, then the CPU's conversion.
bool Read(unsigned width, unsigned height, std::vector<uint32_t>& out, uint64_t* wait_ns, uint64_t* copy_ns);
// The GPU gave no answer to two copies, seconds long: it is not coming back in this process (its driver's fault), and a
// call that waits for it (Close, the core's unload) may never return. The caller says so and ends the process.
bool Dead();
// Tests: the next Read's copy is not handed to the GPU, so its answer never comes; for_good: nor any after it.
void LoseCopy(bool for_good);
// Our command buffer, fence and read-back buffer (after the core's context_destroy). The core's device and the
// instance stay: its threads may outlive this, as the core library does.
void Close();
}  // namespace lrvk
