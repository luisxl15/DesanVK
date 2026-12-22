/**
 * @file    gpu/render/upscale_fsr.cpp
 * @brief   NBA: AMD FSR 3.1 for the main view (upscale.h), through the FidelityFX API's Vulkan loader
 *          (amd_fidelityfx_loader_vk.dll beside the executable, which loads amd_fidelityfx_upscaler_vk.dll).
 *
 * Loaded at the first use, not linked: without the DLLs (or off Vulkan) FsrDispatchLocked says no and the view is
 * stretched as with renut_upscaler=bilinear. The upscaler records compute work into Renut's command list; it binds
 * pipelines and descriptor sets plume caches, so those caches are cleared after it.
 */
#include "renut_engine/gpu/render/upscale_fsr.h"

#if defined(_WIN32) && defined(RENUT_HAS_FFX)

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <string_view>
#include <unordered_map>

#include <plume_vulkan.h>

#ifndef _WINDOWS
#define _WINDOWS
#endif
#include <ffx_api.h>
#include <ffx_api_loader.h>
#include <ffx_framegeneration.h>
#include <ffx_upscale.h>
#include <vk/ffx_api_vk.h>

#include "renut_engine/gpu/banjo_renut_record.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/upscale.h"  // UpscaleFrameIndex

#include <cstdlib>
#include <string>
#include <vector>

namespace renut::gpu {

namespace {

HMODULE g_module = nullptr;
bool g_load_failed = false;
ffxFunctions g_ffx = {};
ffxContext g_context = nullptr;
// FSR 4 (renut_upscaler=fsr4): desanvk_fsr4.dll, the FidelityFX API over AMD's FSR 4.1.2 networks (thirdparty/fsr4up-vk,
// ported to Windows): its INT8 networks run on GPUs AMD's own DLL offers no FSR 4 on.
HMODULE g_module4 = nullptr;
ffxFunctions g_ffx4 = {};
bool g_fsr4_unavailable = false;
const ffxFunctions *g_ctx_fns = &g_ffx;  // the functions of whichever made g_context
bool g_context_fsr4 = false;
uint32_t g_context_size[4] = {};  // render w, h, output w, h

// A context replaced while the game runs (another size, FSR 3.1 <-> 4, the menu's options): the frames still on the
// GPU dispatch its pipelines and sets, so it is destroyed only some frames later, as XeSS and DLSS do theirs.
struct Retired {
  ffxContext context;
  const ffxFunctions *fns;
  uint32_t frame;
};
std::vector<Retired> g_retired;

void Retire(ffxContext &context, const ffxFunctions *fns) {
  // What is recorded and not yet played dispatches whatever the global names when it plays: it plays first.
  if (context)
    banjo::renut_gpu::record::Drain();
  if (context)
    g_retired.push_back({context, fns, UpscaleFrameIndex()});
  context = nullptr;
}

void DestroyRetired(bool all) {
  const uint32_t frame = UpscaleFrameIndex();
  for (size_t i = 0; i < g_retired.size();) {
    if (all || frame - g_retired[i].frame >= 8) {
      g_retired[i].fns->DestroyContext(&g_retired[i].context, nullptr);
      g_retired[i] = g_retired.back();
      g_retired.pop_back();
    } else {
      ++i;
    }
  }
}

void Message(uint32_t type, const wchar_t *message) {
  static uint32_t logged = 0;
  if (logged++ < 32) {
    char text[512];
    size_t n = 0;
    for (; message[n] && n < sizeof(text) - 1; ++n) text[n] = message[n] < 128 ? char(message[n]) : '?';
    text[n] = 0;
    RGPU_WARN("FSR ({}): {}", type, text);
  }
}

bool Load() {
  if (g_module)
    return true;
  if (g_load_failed)
    return false;
  g_module = LoadLibraryW(L"amd_fidelityfx_loader_vk.dll");
  if (!g_module) {
    g_load_failed = true;
    RGPU_WARN("FSR: amd_fidelityfx_loader_vk.dll not found beside the executable; the view is stretched");
    return false;
  }
  ffxLoadFunctions(&g_ffx, g_module);
  if (!g_ffx.CreateContext || !g_ffx.Dispatch || !g_ffx.DestroyContext) {
    g_load_failed = true;
    RGPU_WARN("FSR: the loader has no ffxCreateContext/ffxDispatch");
    return false;
  }
  return true;
}

FfxApiResource Resource(plume::RenderTexture *texture, uint32_t width, uint32_t height, uint32_t state,
                        uint32_t usage) {
  auto *vk = static_cast<plume::VulkanTexture *>(texture);
  FfxApiResource r = {};
  r.resource = reinterpret_cast<void *>(vk->vk);
  r.description.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
  r.description.format = ffxApiGetSurfaceFormatVK(vk->imageFormat);
  r.description.width = width;
  r.description.height = height;
  r.description.depth = 1;
  r.description.mipCount = 1;
  r.description.flags = FFX_API_RESOURCE_FLAGS_NONE;
  r.description.usage = usage;
  r.state = state;
  return r;
}

// DESANVK_FSR_PROFILE=1 (diagnostic): the GPU time of every dispatch of the FFX backends, by pipeline, in the log. They call
// the device through the function they are given (backend.deviceContext.vkDeviceProcAddr), which is ours then.
namespace ffx_calls {

PFN_vkCreateComputePipelines create_pipelines = nullptr;
PFN_vkCreateShaderModule create_module = nullptr;
PFN_vkCmdBindPipeline bind_pipeline = nullptr;
PFN_vkCmdDispatch dispatch = nullptr;
PFN_vkCmdDispatchIndirect dispatch_indirect = nullptr;
VkDevice device = VK_NULL_HANDLE;
VkPhysicalDevice physical = VK_NULL_HANDLE;

bool Profiling() {
  static const bool on = std::getenv("DESANVK_FSR_PROFILE") != nullptr;
  return on;
}

struct ModuleInfo {
  bool half = false;
  uint32_t words = 0;
};
struct PipelineInfo {
  std::string name;
  ModuleInfo module;
};
std::mutex mutex;
std::unordered_map<VkShaderModule, ModuleInfo> modules;
std::unordered_map<VkPipeline, PipelineInfo> pipelines;

constexpr uint32_t kSlots = 6, kMarks = 96;
struct Slot {
  VkQueryPool pool = VK_NULL_HANDLE;
  VkPipeline marks[kMarks] = {};
  uint32_t size[kMarks][3] = {};
  uint32_t count = 0;  // marks[0] is the start
};
struct Total {
  double ms = 0.0;
  uint32_t runs = 0;
  uint32_t size[3] = {};
};
struct Work {  // one of the backends: the upscaler, or the frame generation
  const char *name;
  Slot slots[kSlots];
  uint32_t slot = 0;
  std::unordered_map<VkPipeline, Total> totals;
  uint32_t frames = 0;
};
Work upscaler{"upscaler"}, generation{"generation"};
Slot *open = nullptr;
VkPipeline bound = VK_NULL_HANDLE;

void Mark(VkCommandBuffer cmd, uint32_t x, uint32_t y, uint32_t z) {
  if (!open || open->count >= kMarks)
    return;
  vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, open->pool, open->count);
  open->marks[open->count] = bound;
  open->size[open->count][0] = x, open->size[open->count][1] = y, open->size[open->count][2] = z;
  ++open->count;
}

// Around one frame's work of a backend: the slot of kSlots frames ago is read, then reused.
void Begin(Work &w, VkCommandBuffer cmd) {
  if (!Profiling())
    return;
  Slot &s = w.slots[w.slot++ % kSlots];
  if (!s.pool) {
    VkQueryPoolCreateInfo info = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = kMarks;
    if (vkCreateQueryPool(device, &info, nullptr, &s.pool) != VK_SUCCESS)
      return;
  }
  uint64_t t[kMarks];
  if (s.count > 1 && vkGetQueryPoolResults(device, s.pool, 0, s.count, sizeof(t), t, 8, VK_QUERY_RESULT_64_BIT) ==
                         VK_SUCCESS) {
    static float period = 0.0f;
    if (period == 0.0f) {
      VkPhysicalDeviceProperties props;
      vkGetPhysicalDeviceProperties(physical, &props);
      period = props.limits.timestampPeriod;
    }
    for (uint32_t i = 1; i < s.count; ++i) {
      Total &total = w.totals[s.marks[i]];
      total.ms += double(t[i] - t[i - 1]) * period * 1e-6;
      ++total.runs;
      std::memcpy(total.size, s.size[i], sizeof(total.size));
    }
    if (++w.frames == 600) {
      std::vector<std::pair<VkPipeline, Total>> list(w.totals.begin(), w.totals.end());
      std::sort(list.begin(), list.end(), [](const auto &a, const auto &b) { return a.second.ms > b.second.ms; });
      double sum = 0.0;
      for (const auto &e : list) sum += e.second.ms;
      std::lock_guard lock(mutex);
      RGPU_INFO("FSR passes ({}): {:.3f} ms a frame", w.name, sum / w.frames);
      for (const auto &e : list) {
        const PipelineInfo &p = pipelines[e.first];
        RGPU_INFO("  {:7.3f} ms  {:.2f}x  {}x{}x{}  {}  {} words  {}", e.second.ms / w.frames,
                  double(e.second.runs) / w.frames, e.second.size[0], e.second.size[1], e.second.size[2],
                  p.module.half ? "fp16" : "fp32", p.module.words, p.name);
      }
      w.totals.clear();
      w.frames = 0;
    }
  }
  s.count = 0;
  vkCmdResetQueryPool(cmd, s.pool, 0, kMarks);
  open = &s;
  bound = VK_NULL_HANDLE;
  Mark(cmd, 0, 0, 0);
}

void End() { open = nullptr; }

VKAPI_ATTR VkResult VKAPI_CALL CreateModule(VkDevice device, const VkShaderModuleCreateInfo *info,
                                            const VkAllocationCallbacks *alloc, VkShaderModule *out) {
  const VkResult rc = create_module(device, info, alloc, out);
  if (rc == VK_SUCCESS) {
    ModuleInfo m;
    m.words = uint32_t(info->codeSize / 4);
    for (uint32_t i = 5; i + 1 < m.words && (info->pCode[i] & 0xFFFF) == 17; i += 2)  // OpCapability
      m.half = m.half || info->pCode[i + 1] == 9;                                     // Float16
    std::lock_guard lock(mutex);
    modules[*out] = m;
  }
  return rc;
}

VKAPI_ATTR VkResult VKAPI_CALL CreatePipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                               const VkComputePipelineCreateInfo *infos,
                                               const VkAllocationCallbacks *alloc, VkPipeline *out) {
  const VkResult rc = create_pipelines(device, cache, count, infos, alloc, out);
  if (rc == VK_SUCCESS) {
    std::lock_guard lock(mutex);
    for (uint32_t i = 0; i < count; ++i) {
      PipelineInfo p;
      p.name = infos[i].stage.pName ? infos[i].stage.pName : "?";
      if (auto it = modules.find(infos[i].stage.module); it != modules.end())
        p.module = it->second;
      pipelines[out[i]] = p;
    }
  }
  return rc;
}

VKAPI_ATTR void VKAPI_CALL BindPipeline(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline) {
  bind_pipeline(cmd, point, pipeline);
  bound = pipeline;
}
VKAPI_ATTR void VKAPI_CALL Dispatch(VkCommandBuffer cmd, uint32_t x, uint32_t y, uint32_t z) {
  dispatch(cmd, x, y, z);
  Mark(cmd, x, y, z);
}
VKAPI_ATTR void VKAPI_CALL DispatchIndirect(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset) {
  dispatch_indirect(cmd, buffer, offset);
  Mark(cmd, 0, 0, 0);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ProcAddr(VkDevice device, const char *name) {
  const PFN_vkVoidFunction real = vkGetDeviceProcAddr(device, name);
  if (!real)
    return real;
  const std::string_view n = name;
  if (n == "vkCreateComputePipelines") {
    create_pipelines = reinterpret_cast<PFN_vkCreateComputePipelines>(real);
    return reinterpret_cast<PFN_vkVoidFunction>(&CreatePipelines);
  }
  if (n == "vkCreateShaderModule") {
    create_module = reinterpret_cast<PFN_vkCreateShaderModule>(real);
    return reinterpret_cast<PFN_vkVoidFunction>(&CreateModule);
  }
  if (n == "vkCmdBindPipeline") {
    bind_pipeline = reinterpret_cast<PFN_vkCmdBindPipeline>(real);
    return reinterpret_cast<PFN_vkVoidFunction>(&BindPipeline);
  }
  if (n == "vkCmdDispatch") {
    dispatch = reinterpret_cast<PFN_vkCmdDispatch>(real);
    return reinterpret_cast<PFN_vkVoidFunction>(&Dispatch);
  }
  if (n == "vkCmdDispatchIndirect") {
    dispatch_indirect = reinterpret_cast<PFN_vkCmdDispatchIndirect>(real);
    return reinterpret_cast<PFN_vkVoidFunction>(&DispatchIndirect);
  }
  return real;
}

PFN_vkGetDeviceProcAddr For(const plume::VulkanDevice *of) {
  device = of->vk, physical = of->physicalDevice;
  return Profiling() ? &ProcAddr : vkGetDeviceProcAddr;
}

} // namespace ffx_calls

bool EnsureContext(plume::RenderDevice *device, const UpscaleFrame &f) {
  const uint32_t size[4] = {f.render_width, f.render_height, f.output_width, f.output_height};
  const bool want4 = f.fsr4 && !g_fsr4_unavailable;
  DestroyRetired(false);
  if (g_context && std::memcmp(size, g_context_size, sizeof(size)) == 0 && g_context_fsr4 == want4)
    return true;
  Retire(g_context, g_ctx_fns);
  auto *vk_device = static_cast<plume::VulkanDevice *>(device);
  ffxCreateBackendVKDesc backend = {};
  backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
  backend.deviceContext.vkDevice = vk_device->vk;
  backend.deviceContext.vkPhysicalDevice = vk_device->physicalDevice;
  backend.deviceContext.vkDeviceProcAddr = ffx_calls::For(vk_device);
  ffxCreateContextDescUpscale desc = {};
  desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
  desc.header.pNext = &backend.header;
  // The game's colour is 8-bit gamma (LDR): no HDR, perceptual colour. Its depth is inverted (cleared to 0, GEQUAL).
  desc.flags = FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE | FFX_UPSCALE_ENABLE_DEPTH_INVERTED;
  desc.maxRenderSize = {f.render_width, f.render_height};
  desc.maxUpscaleSize = {f.output_width, f.output_height};
  desc.fpMessage = reinterpret_cast<ffxApiMessage>(&Message);
  if (want4) {
    if (!g_module4) {
      g_module4 = LoadLibraryW(L"desanvk_fsr4.dll");
      if (g_module4)
        ffxLoadFunctions(&g_ffx4, g_module4);
    }
    const ffxReturnCode_t rc4 = g_module4 && g_ffx4.CreateContext && g_ffx4.Dispatch && g_ffx4.DestroyContext
                                    ? g_ffx4.CreateContext(&g_context, &desc.header, nullptr)
                                    : FFX_API_RETURN_NO_PROVIDER;
    if (rc4 == FFX_API_RETURN_OK) {
      g_ctx_fns = &g_ffx4;
      g_context_fsr4 = true;
      std::memcpy(g_context_size, size, sizeof(size));
      const char *provider = "?";
      ffxQueryGetProviderVersion pv = {};
      pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
      if (g_ffx4.Query && g_ffx4.Query(&g_context, &pv.header) == FFX_API_RETURN_OK && pv.versionName)
        provider = pv.versionName;
      RGPU_INFO("FSR {}: {}x{} -> {}x{}", provider, f.render_width, f.render_height, f.output_width, f.output_height);
      return true;
    }
    g_context = nullptr;
    g_fsr4_unavailable = true;
    RGPU_WARN("FSR 4: {} ({}); FSR 3.1 instead", g_module4 ? "no network for this GPU" : "desanvk_fsr4.dll not found",
              rc4);
  }
  g_ctx_fns = &g_ffx;
  g_context_fsr4 = false;
  // The runtime's upscaler versions for this device (FSR 4's appear only where the runtime takes the device for it).
  // DESANVK_FSR_VERSION=<text>: the first version whose name contains it, instead of the runtime's choice.
  ffxOverrideVersion override = {};
  if (g_ffx.Query) {
    uint64_t count = 0;
    ffxQueryDescGetVersions q = {};
    q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    q.device = &backend.deviceContext;
    q.outputCount = &count;
    g_ffx.Query(nullptr, &q.header);
    uint64_t ids[16] = {};
    const char *names[16] = {};
    count = std::min<uint64_t>(count, 16);
    q.versionIds = ids;
    q.versionNames = names;
    if (count && g_ffx.Query(nullptr, &q.header) == FFX_API_RETURN_OK) {
      const char *want = std::getenv("DESANVK_FSR_VERSION");
      for (uint64_t i = 0; i < count; ++i) {
        RGPU_INFO("FSR: upscaler version available: {} (id {:X})", names[i] ? names[i] : "?", ids[i]);
        if (want && !override.versionId && names[i] && std::string(names[i]).find(want) != std::string::npos)
          override.versionId = ids[i];
      }
      if (override.versionId) {
        override.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
        override.header.pNext = desc.header.pNext;
        desc.header.pNext = &override.header;
      }
    }
  }
  const ffxReturnCode_t rc = g_ffx.CreateContext(&g_context, &desc.header, nullptr);
  if (rc != FFX_API_RETURN_OK) {
    RGPU_WARN("FSR: context creation failed ({}); the view is stretched", rc);
    g_context = nullptr;
    g_load_failed = true;  // not again every frame
    return false;
  }
  std::memcpy(g_context_size, size, sizeof(size));
  const char *provider = "?";
  if (g_ffx.Query) {
    ffxQueryGetProviderVersion pv = {};
    pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    if (g_ffx.Query(&g_context, &pv.header) == FFX_API_RETURN_OK && pv.versionName)
      provider = pv.versionName;
  }
  RGPU_INFO("FSR {}: {}x{} -> {}x{}", provider, f.render_width, f.render_height, f.output_width, f.output_height);
  return true;
}

} // namespace

bool FsrDispatchLocked(plume::RenderDevice *device, plume::RenderCommandList *cmd, const UpscaleFrame &f) {
  if (!device || !cmd || !Load() || !EnsureContext(device, f))
    return false;
  const uint32_t read = FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ;
  ffxDispatchDescUpscale d = {};
  d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
  d.color = Resource(f.color, f.color_width, f.color_height, read, FFX_API_RESOURCE_USAGE_READ_ONLY);
  d.depth = Resource(f.depth, f.render_width, f.render_height, read, FFX_API_RESOURCE_USAGE_READ_ONLY);
  d.motionVectors = Resource(f.motion, f.render_width, f.render_height, read, FFX_API_RESOURCE_USAGE_READ_ONLY);
  d.output = Resource(f.output, f.output_width, f.output_height, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS,
                      FFX_API_RESOURCE_USAGE_UAV);
  d.jitterOffset = {f.jitter_x, f.jitter_y};
  d.motionVectorScale = {float(f.render_width), float(f.render_height)};  // the vectors are in UV
  d.renderSize = {f.render_width, f.render_height};
  d.upscaleSize = {f.output_width, f.output_height};
  d.enableSharpening = f.sharpness > 0.0f;
  d.sharpness = f.sharpness;
  d.frameTimeDelta = f.frame_ms;
  d.preExposure = 1.0f;
  d.reset = f.reset;
  d.cameraNear = f.camera_near;
  d.cameraFar = f.camera_far;
  d.cameraFovAngleVertical = f.fov_y;
  d.viewSpaceToMetersFactor = 1.0f;
  d.flags = 0;
  // Renut may record into a proxy that a worker plays on the real list later (banjo_renut_record): the dispatch goes
  // into that stream, and runs on the real Vulkan command buffer at this point of it.
  banjo::renut_gpu::record::RunOnReal(
      cmd,
      [](plume::RenderCommandList *real, const void *data) {
        ffxDispatchDescUpscale desc;
        std::memcpy(&desc, data, sizeof(desc));
        auto *vk_cmd = static_cast<plume::VulkanCommandList *>(real);
        desc.commandList = reinterpret_cast<void *>(vk_cmd->vk);
        ffx_calls::Begin(ffx_calls::upscaler, vk_cmd->vk);
        const ffxReturnCode_t rc = g_ctx_fns->Dispatch(&g_context, &desc.header);
        ffx_calls::End();
        // The upscaler bound its own compute pipelines and sets on the command buffer.
        vk_cmd->boundComputePipeline = VK_NULL_HANDLE;
        vk_cmd->activeComputePipelineLayout = nullptr;
        if (rc != FFX_API_RETURN_OK) {
          static uint32_t logged = 0;
          if (logged++ < 8)
            RGPU_WARN("FSR: dispatch failed ({})", rc);
        }
      },
      &d, sizeof(d));
  return true;
}

// Frame generation (frame_gen.h): a context of its own, in the mode that only interpolates
// (FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY): Renut presents the generated frame itself. Configure, prepare
// (depth and vectors) and dispatch run in that order where the recorded stream plays.
namespace {
ffxContext g_fg_context = nullptr;
uint32_t g_fg_size[5] = {};  // width, height, render w, h, format
bool g_fg_failed = false;

bool EnsureFrameGenContext(plume::RenderDevice *device, const FrameGenFrame &f) {
  const uint32_t format = UpscaleImageFormat(f.present_color);
  const uint32_t size[5] = {f.width, f.height, f.render_width, f.render_height, format};
  DestroyRetired(false);
  if (g_fg_context && std::memcmp(size, g_fg_size, sizeof(size)) == 0)
    return true;
  if (g_fg_failed)
    return false;
  Retire(g_fg_context, &g_ffx);  // as the upscaler's: frames on the GPU still run it
  auto *vk_device = static_cast<plume::VulkanDevice *>(device);
  ffxCreateBackendVKDesc backend = {};
  backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
  backend.deviceContext.vkDevice = vk_device->vk;
  backend.deviceContext.vkPhysicalDevice = vk_device->physicalDevice;
  backend.deviceContext.vkDeviceProcAddr = ffx_calls::For(vk_device);
  ffxCreateContextDescFrameGeneration desc = {};
  desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
  desc.header.pNext = &backend.header;
  // Vectors at the render size, without the jitter; LDR; the game's depth is inverted (1 near).
  desc.flags = FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED;
  desc.displaySize = {f.width, f.height};
  desc.maxRenderSize = {f.render_width, f.render_height};
  desc.backBufferFormat = ffxApiGetSurfaceFormatVK(VkFormat(format));
  const ffxReturnCode_t rc = g_ffx.CreateContext(&g_fg_context, &desc.header, nullptr);
  if (rc != FFX_API_RETURN_OK) {
    RGPU_WARN("FSR frame generation: context creation failed ({})", rc);
    g_fg_context = nullptr;
    g_fg_failed = true;
    return false;
  }
  std::memcpy(g_fg_size, size, sizeof(size));
  RGPU_INFO("FSR frame generation: {}x{} (vectors {}x{}, format {})", f.width, f.height, f.render_width,
            f.render_height, format);
  return true;
}

struct FrameGenRecorded {
  ffxConfigureDescFrameGeneration config;
  ffxDispatchDescFrameGenerationPrepareV2 prepare;
  ffxDispatchDescFrameGeneration dispatch;
};

void RunFrameGen(plume::RenderCommandList *real, const void *data) {
  FrameGenRecorded r;
  std::memcpy(&r, data, sizeof(r));
  auto *vk_cmd = static_cast<plume::VulkanCommandList *>(real);
  r.prepare.commandList = reinterpret_cast<void *>(vk_cmd->vk);
  r.dispatch.commandList = reinterpret_cast<void *>(vk_cmd->vk);
  ffx_calls::Begin(ffx_calls::generation, vk_cmd->vk);
  ffxReturnCode_t rc = g_ffx.Configure(&g_fg_context, &r.config.header);
  if (rc == FFX_API_RETURN_OK)
    rc = g_ffx.Dispatch(&g_fg_context, &r.prepare.header);
  if (rc == FFX_API_RETURN_OK)
    rc = g_ffx.Dispatch(&g_fg_context, &r.dispatch.header);
  ffx_calls::End();
  vk_cmd->boundComputePipeline = VK_NULL_HANDLE;
  vk_cmd->activeComputePipelineLayout = nullptr;
  if (rc != FFX_API_RETURN_OK) {
    static uint32_t logged = 0;
    if (logged++ < 8)
      RGPU_WARN("FSR frame generation: dispatch failed ({})", rc);
  }
}

} // namespace

bool FsrFrameGenLocked(plume::RenderDevice *device, plume::RenderCommandList *cmd, const FrameGenFrame &f) {
  if (!device || !cmd || !Load() || !g_ffx.Configure || !EnsureFrameGenContext(device, f))
    return false;
  const uint32_t read = FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ;
  FrameGenRecorded r = {};
  ffxConfigureDescFrameGeneration &c = r.config;
  c.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
  c.frameGenerationEnabled = true;
  c.allowAsyncWorkloads = false;
  c.flags = FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY;
  static const bool debug_view = std::getenv("DESANVK_FG_DEBUG") != nullptr;  // FFX's own views of its inputs
  if (debug_view)
    c.flags |= FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_VIEW;
  c.onlyPresentGenerated = false;
  c.generationRect = {0, 0, int32_t(f.width), int32_t(f.height)};
  c.frameID = f.frame_id;
  // The frame before its HUD: the generation interpolates that and lays the HUD of the real frame over it.
  if (f.hudless)
    c.HUDLessColor = Resource(f.hudless, f.width, f.height, read, FFX_API_RESOURCE_USAGE_READ_ONLY);
  ffxDispatchDescFrameGenerationPrepareV2 &p = r.prepare;
  p.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
  p.frameID = f.frame_id;
  p.flags = 0;
  p.renderSize = {f.render_width, f.render_height};
  p.jitterOffset = {f.jitter_x, f.jitter_y};
  p.motionVectorScale = {float(f.render_width), float(f.render_height)};  // the vectors are in UV
  p.frameTimeDelta = f.frame_ms;
  p.reset = f.reset;
  p.cameraNear = f.camera_near;
  p.cameraFar = f.camera_far;
  p.cameraFovAngleVertical = f.fov_y;
  p.viewSpaceToMetersFactor = 1.0f;
  p.depth = Resource(f.depth, f.render_width, f.render_height, read, FFX_API_RESOURCE_USAGE_READ_ONLY);
  p.motionVectors = Resource(f.motion, f.render_width, f.render_height, read, FFX_API_RESOURCE_USAGE_READ_ONLY);
  std::memcpy(p.cameraPosition, f.camera_pos, sizeof(p.cameraPosition));
  std::memcpy(p.cameraUp, f.camera_up, sizeof(p.cameraUp));
  std::memcpy(p.cameraRight, f.camera_right, sizeof(p.cameraRight));
  std::memcpy(p.cameraForward, f.camera_forward, sizeof(p.cameraForward));
  ffxDispatchDescFrameGeneration &d = r.dispatch;
  d.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION;
  d.presentColor = Resource(f.present_color, f.width, f.height, read, FFX_API_RESOURCE_USAGE_READ_ONLY);
  d.outputs[0] = Resource(f.output, f.width, f.height, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS,
                          FFX_API_RESOURCE_USAGE_UAV);
  d.numGeneratedFrames = 1;
  d.reset = f.reset;
  d.backbufferTransferFunction = FFX_API_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
  d.minMaxLuminance[0] = 0.0f;
  d.minMaxLuminance[1] = 1.0f;
  d.generationRect = {0, 0, int32_t(f.width), int32_t(f.height)};
  d.frameID = f.frame_id;
  banjo::renut_gpu::record::RunOnReal(cmd, &RunFrameGen, &r, sizeof(r));
  return true;
}

void FsrShutdown() {
  DestroyRetired(true);
  if (g_context)
    g_ctx_fns->DestroyContext(&g_context, nullptr);
  g_context = nullptr;
}

} // namespace renut::gpu

#else

namespace renut::gpu {
bool FsrDispatchLocked(plume::RenderDevice *, plume::RenderCommandList *, const UpscaleFrame &) { return false; }
bool FsrFrameGenLocked(plume::RenderDevice *, plume::RenderCommandList *, const FrameGenFrame &) { return false; }
void FsrShutdown() {}
} // namespace renut::gpu

#endif
