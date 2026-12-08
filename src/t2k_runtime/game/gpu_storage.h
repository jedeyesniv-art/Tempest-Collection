#pragma once
#include "game_memory.h"
#include <source_location>
namespace tempest2000 {
struct GpuStorageRequest {
    GameAddress program;
    GameAddress framebuffer;
    uint32_t selector;
    bool particle_pixels=false;
    bool feedback_history=false;
    GameAddress claw=0;
};
// Executes a completed-storage contract only. This does not implement the GPU
// loader, instruction memory, MMIO registers, interrupts or asynchronous waits.
// Unsupported program/selector pairs fail rather than producing empty output.
void execute_gpu_storage(GameMemory&,const GpuStorageRequest&);
// where: the C++ call site (an identity for the collection's remaster capture: GameMemory::gpu_capture).
void submit_gpu_draw(GameMemory&,GameAddress program,bool particle_pixels=false,bool feedback_history=false,GameAddress claw=0,
                     std::source_location where=std::source_location::current());
}
