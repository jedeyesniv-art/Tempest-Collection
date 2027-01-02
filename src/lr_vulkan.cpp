// lr_vulkan.cpp - see lr_vulkan.h.
#include "lr_vulkan.h"
#include "app_paths.h"

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "../third_party/vita3k-libretro/vita3k/libretro/libretro_vulkan.h"

#include <SDL3/SDL.h>
#include <dlfcn.h>

#include <cstdio>
#include <cstring>
#include <mutex>

namespace lrvk {
namespace {

PFN_vkGetInstanceProcAddr gipa = nullptr;
VkInstance g_instance = VK_NULL_HANDLE;
VkPhysicalDevice g_gpu = VK_NULL_HANDLE;
VkDevice g_device = VK_NULL_HANDLE;
VkQueue g_queue = VK_NULL_HANDLE;
uint32_t g_family = 0;
retro_hw_render_interface_vulkan g_iface{};
std::mutex g_queue_lock;

// What the core handed over for the coming picture
retro_vulkan_image g_image{};
bool g_has_image = false;
std::vector<VkSemaphore> g_wait;
std::vector<VkCommandBuffer> g_cmds;
VkSemaphore g_signal = VK_NULL_HANDLE;

// Ours: one command buffer, its fence, a host-visible buffer the picture is copied into
VkCommandPool g_pool = VK_NULL_HANDLE;
VkCommandBuffer g_cb = VK_NULL_HANDLE;
VkFence g_fence = VK_NULL_HANDLE;
VkBuffer g_buffer = VK_NULL_HANDLE;
VkDeviceMemory g_memory = VK_NULL_HANDLE;
VkDeviceSize g_capacity = 0;
void* g_mapped = nullptr;
bool g_coherent = false;
bool g_dead = false;
int g_lose = 0;   // (LoseCopy: 1 = the next, 2 = all)
unsigned g_lost = 0;   // copies asked for again

#define VKFN(name) PFN_##name name = nullptr
VKFN(vkCreateInstance);
VKFN(vkEnumerateInstanceExtensionProperties);
VKFN(vkEnumeratePhysicalDevices);
VKFN(vkGetPhysicalDeviceMemoryProperties);
VKFN(vkGetPhysicalDeviceProperties);
VKFN(vkGetDeviceProcAddr);
VKFN(vkCreateCommandPool);
VKFN(vkDestroyCommandPool);
VKFN(vkAllocateCommandBuffers);
VKFN(vkCreateFence);
VKFN(vkDestroyFence);
VKFN(vkWaitForFences);
VKFN(vkGetFenceStatus);
VKFN(vkResetFences);
VKFN(vkResetCommandBuffer);
VKFN(vkBeginCommandBuffer);
VKFN(vkEndCommandBuffer);
VKFN(vkCmdPipelineBarrier);
VKFN(vkCmdCopyImageToBuffer);
VKFN(vkQueueSubmit);
VKFN(vkCreateBuffer);
VKFN(vkDestroyBuffer);
VKFN(vkGetBufferMemoryRequirements);
VKFN(vkAllocateMemory);
VKFN(vkFreeMemory);
VKFN(vkBindBufferMemory);
VKFN(vkMapMemory);
VKFN(vkInvalidateMappedMemoryRanges);
VKFN(vkDeviceWaitIdle);
#undef VKFN

template <typename T> bool Inst(T& f, const char* name) {
  f = reinterpret_cast<T>(gipa(g_instance, name));
  return f != nullptr;
}
template <typename T> bool Dev(T& f, const char* name) {
  f = reinterpret_cast<T>(vkGetDeviceProcAddr(g_device, name));
  return f != nullptr;
}

// libretro's Vulkan interface. One sync index: every picture is copied and waited for before retro_run returns, so the
// core may reuse what it drew with at once.
void SetImage(void*, const retro_vulkan_image* image, uint32_t n, const VkSemaphore* sems, uint32_t) {
  g_has_image = image != nullptr;
  if (image) g_image = *image;
  g_wait.assign(sems, sems + n);
}
uint32_t GetSyncIndex(void*) { return 0; }
uint32_t GetSyncIndexMask(void*) { return 1; }
void SetCommandBuffers(void*, uint32_t n, const VkCommandBuffer* cmds) { g_cmds.assign(cmds, cmds + n); }
void WaitSyncIndex(void*) {}
void LockQueue(void*) { g_queue_lock.lock(); }
void UnlockQueue(void*) { g_queue_lock.unlock(); }
void SetSignalSemaphore(void*, VkSemaphore s) { g_signal = s; }

bool OpenLibrary(std::string* err) {
  if (gipa) return true;
  // Beside the program first (what a release ships), then the Vulkan loader / MoltenVK where the system or Homebrew
  // has them (development).
  const std::string here = (apppaths::Programs() / "libMoltenVK.dylib").string();
  for (const std::string& name : {here, std::string("libvulkan.1.dylib"), std::string("libMoltenVK.dylib"),
                                  std::string("/opt/homebrew/lib/libMoltenVK.dylib"),
                                  std::string("/usr/local/lib/libMoltenVK.dylib")}) {
    if (void* lib = dlopen(name.c_str(), RTLD_NOW | RTLD_LOCAL)) {
      gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
      if (gipa) {
        std::fprintf(stderr, "lr vulkan: %s\n", name.c_str());
        return true;
      }
    }
  }
  *err = "Vulkan: no MoltenVK (libMoltenVK.dylib beside the program, or brew install molten-vk)";
  return false;
}

bool HasExtension(const std::vector<VkExtensionProperties>& list, const char* name) {
  for (const auto& e : list)
    if (std::strcmp(e.extensionName, name) == 0) return true;
  return false;
}

void Say(const std::string& what) {
  std::fprintf(stderr, "lr vulkan: %s\n", what.c_str());
}

// The copy's fence. Never waited for without an end: on a Galaxy S24 its signal did not come (the Museum's
// Android TxK, 2026-12-30: two threads on the queue at once, see g_iface.handle), and TxK stood still for good. In
// short steps, as each new wait looks at the fence afresh.
bool WaitForCopy(uint64_t limit_ns) {
  const uint64_t t0 = SDL_GetTicksNS();
  for (int steps = 1;; ++steps) {
    const VkResult r = vkWaitForFences(g_device, 1, &g_fence, VK_TRUE, 50000000ull);
    const uint64_t took = SDL_GetTicksNS() - t0;
    if (r == VK_SUCCESS) {
      if (steps > 1) Say("the copy took " + std::to_string(took / 1000000) + " ms (" + std::to_string(steps) + " waits)");
      return true;
    }
    if (r != VK_TIMEOUT) {
      Say("waiting for the copy failed (" + std::to_string(int(r)) + ")");
      return false;
    }
    if (took >= limit_ns) return false;
  }
}

bool SizeBuffer(VkDeviceSize size) {
  if (size <= g_capacity) return true;
  if (g_buffer) {
    vkDestroyBuffer(g_device, g_buffer, nullptr);
    vkFreeMemory(g_device, g_memory, nullptr);
    g_buffer = VK_NULL_HANDLE;
    g_memory = VK_NULL_HANDLE;
    g_capacity = 0;
  }
  VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bi.size = size;
  bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (vkCreateBuffer(g_device, &bi, nullptr, &g_buffer) != VK_SUCCESS) return false;
  VkMemoryRequirements req{};
  vkGetBufferMemoryRequirements(g_device, g_buffer, &req);
  VkPhysicalDeviceMemoryProperties props{};
  vkGetPhysicalDeviceMemoryProperties(g_gpu, &props);
  // Host-visible, cached for the CPU's reads where there is such a type
  int pick = -1;
  for (int pass = 0; pass < 2 && pick < 0; ++pass)
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
      const VkMemoryPropertyFlags f = props.memoryTypes[i].propertyFlags;
      const VkMemoryPropertyFlags want =
          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | (pass == 0 ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : 0);
      if ((req.memoryTypeBits & (1u << i)) && (f & want) == want) { pick = int(i); break; }
    }
  if (pick < 0) return false;
  g_coherent = props.memoryTypes[pick].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = uint32_t(pick);
  if (vkAllocateMemory(g_device, &ai, nullptr, &g_memory) != VK_SUCCESS) return false;
  vkBindBufferMemory(g_device, g_buffer, g_memory, 0);
  if (vkMapMemory(g_device, g_memory, 0, VK_WHOLE_SIZE, 0, &g_mapped) != VK_SUCCESS) return false;
  g_capacity = size;
  return true;
}

}  // namespace

bool Create(const void* negotiation, std::string* err) {
  const auto* neg = static_cast<const retro_hw_render_context_negotiation_interface_vulkan*>(negotiation);
  if (!neg || neg->interface_type != RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN || !neg->create_device) {
    *err = "Vulkan: the core offers no device of its own";
    return false;
  }
  if (!OpenLibrary(err)) return false;
  if (!Inst(vkCreateInstance, "vkCreateInstance") ||
      !Inst(vkEnumerateInstanceExtensionProperties, "vkEnumerateInstanceExtensionProperties")) {
    *err = "Vulkan: no vkCreateInstance";
    return false;
  }
  static const VkApplicationInfo fallback{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "TxK", 0, "Tempest Collection",
                                          0, VK_MAKE_API_VERSION(0, 1, 1, 0)};
  const VkApplicationInfo* app = neg->get_application_info ? neg->get_application_info() : nullptr;
  uint32_t n = 0;
  vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
  std::vector<VkExtensionProperties> exts(n);
  vkEnumerateInstanceExtensionProperties(nullptr, &n, exts.data());
  std::vector<const char*> on;
  VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  // Through the Vulkan loader, MoltenVK is a "portability" driver it lists only when asked to
  if (HasExtension(exts, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)) {
    on.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    ci.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
  }
  if (HasExtension(exts, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME))
    on.push_back(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
  ci.pApplicationInfo = app ? app : &fallback;
  ci.enabledExtensionCount = uint32_t(on.size());
  ci.ppEnabledExtensionNames = on.data();
  if (VkResult r = vkCreateInstance(&ci, nullptr, &g_instance); r != VK_SUCCESS) {
    *err = "Vulkan: vkCreateInstance failed (" + std::to_string(int(r)) + ")";
    return false;
  }
  if (!Inst(vkEnumeratePhysicalDevices, "vkEnumeratePhysicalDevices") ||
      !Inst(vkGetPhysicalDeviceMemoryProperties, "vkGetPhysicalDeviceMemoryProperties") ||
      !Inst(vkGetPhysicalDeviceProperties, "vkGetPhysicalDeviceProperties") ||
      !Inst(vkGetDeviceProcAddr, "vkGetDeviceProcAddr")) {
    *err = "Vulkan: instance functions missing";
    return false;
  }
  uint32_t count = 1;
  if (vkEnumeratePhysicalDevices(g_instance, &count, &g_gpu) < 0 || !count || !g_gpu) {
    *err = "Vulkan: no GPU";
    return false;
  }
  retro_vulkan_context ctx{};
  if (!neg->create_device(&ctx, g_instance, g_gpu, VK_NULL_HANDLE, gipa, nullptr, 0, nullptr, 0, nullptr) ||
      !ctx.device) {
    *err = "Vulkan: the core could not make its device";
    return false;
  }
  g_gpu = ctx.gpu;
  g_device = ctx.device;
  g_queue = ctx.queue;
  g_family = ctx.queue_family_index;
  VkPhysicalDeviceProperties props{};
  vkGetPhysicalDeviceProperties(g_gpu, &props);
  std::fprintf(stderr, "lr vulkan: %s, API %u.%u\n", props.deviceName, VK_API_VERSION_MAJOR(props.apiVersion),
               VK_API_VERSION_MINOR(props.apiVersion));

  bool ok = Dev(vkCreateCommandPool, "vkCreateCommandPool") && Dev(vkDestroyCommandPool, "vkDestroyCommandPool") &&
            Dev(vkAllocateCommandBuffers, "vkAllocateCommandBuffers") && Dev(vkCreateFence, "vkCreateFence") &&
            Dev(vkDestroyFence, "vkDestroyFence") && Dev(vkWaitForFences, "vkWaitForFences") &&
            Dev(vkGetFenceStatus, "vkGetFenceStatus") &&
            Dev(vkResetFences, "vkResetFences") && Dev(vkResetCommandBuffer, "vkResetCommandBuffer") &&
            Dev(vkBeginCommandBuffer, "vkBeginCommandBuffer") && Dev(vkEndCommandBuffer, "vkEndCommandBuffer") &&
            Dev(vkCmdPipelineBarrier, "vkCmdPipelineBarrier") &&
            Dev(vkCmdCopyImageToBuffer, "vkCmdCopyImageToBuffer") && Dev(vkQueueSubmit, "vkQueueSubmit") &&
            Dev(vkCreateBuffer, "vkCreateBuffer") && Dev(vkDestroyBuffer, "vkDestroyBuffer") &&
            Dev(vkGetBufferMemoryRequirements, "vkGetBufferMemoryRequirements") &&
            Dev(vkAllocateMemory, "vkAllocateMemory") && Dev(vkFreeMemory, "vkFreeMemory") &&
            Dev(vkBindBufferMemory, "vkBindBufferMemory") && Dev(vkMapMemory, "vkMapMemory") &&
            Dev(vkInvalidateMappedMemoryRanges, "vkInvalidateMappedMemoryRanges") &&
            Dev(vkDeviceWaitIdle, "vkDeviceWaitIdle");
  if (!ok) {
    *err = "Vulkan: device functions missing";
    return false;
  }
  VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  pi.queueFamilyIndex = g_family;
  VkCommandBufferAllocateInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  cbi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  cbi.commandBufferCount = 1;
  VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  if (vkCreateCommandPool(g_device, &pi, nullptr, &g_pool) != VK_SUCCESS ||
      (cbi.commandPool = g_pool, vkAllocateCommandBuffers(g_device, &cbi, &g_cb)) != VK_SUCCESS ||
      vkCreateFence(g_device, &fi, nullptr, &g_fence) != VK_SUCCESS) {
    *err = "Vulkan: command buffer / fence";
    return false;
  }

  g_iface = {};
  g_iface.interface_type = RETRO_HW_RENDER_INTERFACE_VULKAN;
  g_iface.interface_version = RETRO_HW_RENDER_INTERFACE_VULKAN_VERSION;
  g_iface.handle = &g_iface;   // never null: the core took no queue lock without one (its patch 0012), so its render thread
                               // and ours submitted at once - on a Galaxy S24 a copy was then lost, and TxK stood still
  g_iface.instance = g_instance;
  g_iface.gpu = g_gpu;
  g_iface.device = g_device;
  g_iface.get_device_proc_addr = vkGetDeviceProcAddr;
  g_iface.get_instance_proc_addr = gipa;
  g_iface.queue = g_queue;
  g_iface.queue_index = g_family;
  g_iface.set_image = SetImage;
  g_iface.get_sync_index = GetSyncIndex;
  g_iface.get_sync_index_mask = GetSyncIndexMask;
  g_iface.set_command_buffers = SetCommandBuffers;
  g_iface.wait_sync_index = WaitSyncIndex;
  g_iface.lock_queue = LockQueue;
  g_iface.unlock_queue = UnlockQueue;
  g_iface.set_signal_semaphore = SetSignalSemaphore;
  return true;
}

const void* Interface() { return g_device ? &g_iface : nullptr; }

bool Dead() { return g_dead; }
void LoseCopy(bool for_good) { g_lose = for_good ? 2 : 1; }

bool Read(unsigned width, unsigned height, std::vector<uint32_t>& out, uint64_t* wait_ns, uint64_t* copy_ns) {
  if (!g_device || !g_has_image || !width || !height || g_dead) return false;
  const uint64_t t0 = SDL_GetTicksNS();
  const VkDeviceSize bytes = VkDeviceSize(width) * height * 4;
  if (!SizeBuffer(bytes)) return false;
  const VkImage image = g_image.create_info.image;
  VkImageSubresourceRange range = g_image.create_info.subresourceRange;
  range.levelCount = 1;
  range.layerCount = 1;

  const auto record = [&] {
  vkResetCommandBuffer(g_cb, 0);
  VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vkBeginCommandBuffer(g_cb, &bi);
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;   // after the core's drawing / copy into it (earlier on this queue)
  b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  b.oldLayout = g_image.image_layout;
  b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = range;
  vkCmdPipelineBarrier(g_cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                       nullptr, 1, &b);
  VkBufferImageCopy region{};
  region.imageSubresource = {range.aspectMask, range.baseMipLevel, range.baseArrayLayer, 1};
  region.imageExtent = {width, height, 1};
  vkCmdCopyImageToBuffer(g_cb, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_buffer, 1, &region);
  b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;   // back as the core left it
  b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  b.newLayout = g_image.image_layout;
  vkCmdPipelineBarrier(g_cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                       nullptr, 1, &b);
  vkEndCommandBuffer(g_cb);
  };
  record();

  // The core's own command buffers (set_command_buffers) go first, in the same submit
  std::vector<VkCommandBuffer> cmds = g_cmds;
  cmds.push_back(g_cb);
  std::vector<VkPipelineStageFlags> stages(g_wait.size(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  si.waitSemaphoreCount = uint32_t(g_wait.size());
  si.pWaitSemaphores = g_wait.data();
  si.pWaitDstStageMask = stages.data();
  si.commandBufferCount = uint32_t(cmds.size());
  si.pCommandBuffers = cmds.data();
  si.signalSemaphoreCount = g_signal ? 1 : 0;
  si.pSignalSemaphores = &g_signal;
  VkResult r;
  {
    std::lock_guard<std::mutex> lock(g_queue_lock);
    r = g_lose ? VK_SUCCESS : vkQueueSubmit(g_queue, 1, &si, g_fence);
    if (g_lose == 1) g_lose = 0;
  }
  g_cmds.clear();
  g_wait.clear();
  g_signal = VK_NULL_HANDLE;
  if (r != VK_SUCCESS) {
    Say("the copy was refused (" + std::to_string(int(r)) + ")");
    return false;
  }
  if (!WaitForCopy(1000000000ull)) {
    // Asked for again with a fence and a command buffer of their own (the first ones may still be the GPU's: left)
    Say("no answer to the copy in a second: asked again (" + std::to_string(++g_lost) + ")");
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkCommandBufferAllocateInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbi.commandPool = g_pool;
    cbi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbi.commandBufferCount = 1;
    const VkFence first = g_fence;
    if (vkCreateFence(g_device, &fi, nullptr, &g_fence) != VK_SUCCESS ||
        vkAllocateCommandBuffers(g_device, &cbi, &g_cb) != VK_SUCCESS) {
      g_dead = true;
      return false;
    }
    record();
    VkSubmitInfo again{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    again.commandBufferCount = 1;
    again.pCommandBuffers = &g_cb;
    {
      std::lock_guard<std::mutex> lock(g_queue_lock);
      r = g_lose ? VK_SUCCESS : vkQueueSubmit(g_queue, 1, &again, g_fence);
    }
    if (r != VK_SUCCESS || !WaitForCopy(3000000000ull)) {
      Say("nor to the second one: the GPU has stopped");
      g_dead = true;
      return false;
    }
    // (which it was: only the first one's signal lost, or all of its work)
    Say(vkGetFenceStatus(g_device, first) == VK_SUCCESS ? "the second one came, and the first with it"
                                                        : "the second one came; the first never did");
  }
  vkResetFences(g_device, 1, &g_fence);
  if (!g_coherent) {
    VkMappedMemoryRange mr{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    mr.memory = g_memory;
    mr.size = VK_WHOLE_SIZE;
    vkInvalidateMappedMemoryRanges(g_device, 1, &mr);
  }
  const uint64_t t1 = SDL_GetTicksNS();

  // XRGB8888 words = B, G, R, X bytes: an RGBA image has R and B swapped
  out.resize(size_t(width) * height);
  const uint32_t* src = static_cast<const uint32_t*>(g_mapped);
  const VkFormat f = g_image.create_info.format;
  if (f == VK_FORMAT_B8G8R8A8_UNORM || f == VK_FORMAT_B8G8R8A8_SRGB) {
    std::memcpy(out.data(), src, size_t(bytes));
  } else {
    for (size_t i = 0, n = out.size(); i < n; ++i) {
      const uint32_t p = src[i];
      out[i] = (p & 0xFF00FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);
    }
  }
  if (wait_ns) *wait_ns = t1 - t0;
  if (copy_ns) *copy_ns = SDL_GetTicksNS() - t1;
  return true;
}

void Close() {
  if (!g_device) return;
  {
    std::lock_guard<std::mutex> lock(g_queue_lock);
    vkDeviceWaitIdle(g_device);
  }
  if (g_buffer) vkDestroyBuffer(g_device, g_buffer, nullptr);
  if (g_memory) vkFreeMemory(g_device, g_memory, nullptr);
  if (g_fence) vkDestroyFence(g_device, g_fence, nullptr);
  if (g_pool) vkDestroyCommandPool(g_device, g_pool, nullptr);
  g_buffer = VK_NULL_HANDLE;
  g_memory = VK_NULL_HANDLE;
  g_fence = VK_NULL_HANDLE;
  g_pool = VK_NULL_HANDLE;
  g_capacity = 0;
  g_has_image = false;
}

}  // namespace lrvk
