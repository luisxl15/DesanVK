/**
 * @file    gpu/render/upscale_xess.cpp
 * @brief   NBA: Intel XeSS (super resolution) for the main view (upscale_provider.h), through libxess.dll beside the
 *          executable, loaded at the first use. It runs on any GPU with DP4a (Intel, NVIDIA from Pascal, AMD RDNA).
 *
 * XeSS 2 asks for Vulkan 1.3, VK_EXT_mutable_descriptor_type and the int8 and integer dot product features: given to
 * plume before the device is made (RequestUpscalerVulkanExtensions). It takes image views, in SHADER_READ_ONLY for the
 * inputs and GENERAL for the output. A new size makes a new context; the old one is destroyed eight frames later,
 * after the GPU has run what was recorded with it.
 */
#include "renut_engine/gpu/render/upscale_provider.h"

#if defined(_WIN32) && defined(RENUT_HAS_XESS)

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include <plume_vulkan.h>

#include <xess_vk.h>

#include "renut_engine/gpu/banjo_renut_record.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/upscale.h"

namespace renut::gpu {

namespace {

struct Api {
  decltype(&xessGetVersion) GetVersion = nullptr;
  decltype(&xessVKGetRequiredInstanceExtensions) GetInstanceExtensions = nullptr;
  decltype(&xessVKGetRequiredDeviceExtensions) GetDeviceExtensions = nullptr;
  decltype(&xessVKCreateContext) CreateContext = nullptr;
  decltype(&xessVKInit) Init = nullptr;
  decltype(&xessVKExecute) Execute = nullptr;
  decltype(&xessDestroyContext) DestroyContext = nullptr;
  decltype(&xessSetVelocityScale) SetVelocityScale = nullptr;
  decltype(&xessSetLoggingCallback) SetLoggingCallback = nullptr;
};

HMODULE g_module = nullptr;
bool g_load_failed = false;
Api g_api;
xess_context_handle_t g_context = nullptr;
uint32_t g_context_key[5] = {};  // render w, h, output w, h, quality
bool g_context_failed = false;
struct Retired {
  xess_context_handle_t context;
  uint32_t frame;
};
std::vector<Retired> g_retired;

template <typename T> bool Get(T &fn, const char *name) {
  fn = reinterpret_cast<T>(GetProcAddress(g_module, name));
  return fn != nullptr;
}

bool Load() {
  if (g_module)
    return true;
  if (g_load_failed)
    return false;
  g_module = LoadLibraryW(L"libxess.dll");
  if (!g_module) {
    g_load_failed = true;
    return false;
  }
  if (!Get(g_api.GetVersion, "xessGetVersion") ||
      !Get(g_api.GetInstanceExtensions, "xessVKGetRequiredInstanceExtensions") ||
      !Get(g_api.GetDeviceExtensions, "xessVKGetRequiredDeviceExtensions") ||
      !Get(g_api.CreateContext, "xessVKCreateContext") || !Get(g_api.Init, "xessVKInit") ||
      !Get(g_api.Execute, "xessVKExecute") || !Get(g_api.DestroyContext, "xessDestroyContext") ||
      !Get(g_api.SetVelocityScale, "xessSetVelocityScale") ||
      !Get(g_api.SetLoggingCallback, "xessSetLoggingCallback")) {
    RGPU_WARN("XeSS: libxess.dll has no Vulkan entry points");
    FreeLibrary(g_module);
    g_module = nullptr;
    g_load_failed = true;
    return false;
  }
  xess_version_t v = {};
  g_api.GetVersion(&v);
  RGPU_INFO("XeSS {}.{}.{} loaded", v.major, v.minor, v.patch);
  return true;
}

void Log(const char *message, xess_logging_level_t level) {
  static uint32_t logged = 0;
  if (level >= XESS_LOGGING_LEVEL_WARNING && logged++ < 32)
    RGPU_WARN("XeSS: {}", message);
}

// The XeSS preset nearest the view's scale (output / render).
xess_quality_settings_t Quality(const UpscaleFrame &f) {
  const float ratio = float(f.output_width) / float(std::max(1u, f.render_width));
  if (ratio < 1.15f) return XESS_QUALITY_SETTING_AA;
  if (ratio < 1.4f) return XESS_QUALITY_SETTING_ULTRA_QUALITY;
  if (ratio < 1.6f) return XESS_QUALITY_SETTING_QUALITY;
  if (ratio < 1.85f) return XESS_QUALITY_SETTING_BALANCED;
  if (ratio < 2.5f) return XESS_QUALITY_SETTING_PERFORMANCE;
  return XESS_QUALITY_SETTING_ULTRA_PERFORMANCE;
}

void DestroyRetired(bool all) {
  const uint32_t frame = UpscaleFrameIndex();
  for (size_t i = 0; i < g_retired.size();) {
    if (all || frame - g_retired[i].frame >= 8) {
      g_api.DestroyContext(g_retired[i].context);
      g_retired[i] = g_retired.back();
      g_retired.pop_back();
    } else {
      ++i;
    }
  }
}

bool EnsureContext(plume::RenderDevice *device, const UpscaleFrame &f) {
  DestroyRetired(false);
  const xess_quality_settings_t quality = Quality(f);
  const uint32_t key[5] = {f.render_width, f.render_height, f.output_width, f.output_height, uint32_t(quality)};
  if (g_context && std::memcmp(key, g_context_key, sizeof(key)) == 0)
    return true;
  if (g_context_failed)
    return false;
  if (g_context) {
    g_retired.push_back({g_context, UpscaleFrameIndex()});
    g_context = nullptr;
  }
  auto *vk_device = static_cast<plume::VulkanDevice *>(device);
  xess_result_t rc = g_api.CreateContext(vk_device->renderInterface->instance, vk_device->physicalDevice,
                                         vk_device->vk, &g_context);
  if (rc != XESS_RESULT_SUCCESS) {
    RGPU_WARN("XeSS: no context on this GPU ({}); the next upscaler is used", int(rc));
    g_context = nullptr;
    g_context_failed = true;
    return false;
  }
  g_api.SetLoggingCallback(g_context, XESS_LOGGING_LEVEL_WARNING, &Log);
  xess_vk_init_params_t init = {};
  init.outputResolution = {f.output_width, f.output_height};
  init.qualitySetting = quality;
  // The game's colour is 8-bit gamma; the vectors are at the render size, unjittered, with the depth (z/w, inverted:
  // the game clears it to 0 and draws with GEQUAL).
  init.initFlags = XESS_INIT_FLAG_LDR_INPUT_COLOR | XESS_INIT_FLAG_INVERTED_DEPTH;
  rc = g_api.Init(g_context, &init);
  if (rc != XESS_RESULT_SUCCESS) {
    RGPU_WARN("XeSS: initialisation failed ({}); the next upscaler is used", int(rc));
    g_api.DestroyContext(g_context);
    g_context = nullptr;
    g_context_failed = true;
    return false;
  }
  // The vectors are in UV: XeSS wants render pixels.
  g_api.SetVelocityScale(g_context, float(f.render_width), float(f.render_height));
  std::memcpy(g_context_key, key, sizeof(key));
  RGPU_INFO("XeSS: {}x{} -> {}x{} (preset {})", f.render_width, f.render_height, f.output_width, f.output_height,
            int(quality));
  return true;
}

xess_vk_image_view_info View(plume::RenderDevice *device, plume::RenderTexture *texture, uint32_t width,
                             uint32_t height) {
  xess_vk_image_view_info v = {};
  v.imageView = reinterpret_cast<VkImageView>(UpscaleImageViewLocked(device, texture));
  v.image = reinterpret_cast<VkImage>(UpscaleImage(texture));
  v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  v.format = VkFormat(UpscaleImageFormat(texture));
  v.width = width;
  v.height = height;
  return v;
}

} // namespace

void XessVulkanExtensions(std::vector<std::string> &instance, uint32_t &api_version) {
  if (!Load())
    return;
  uint32_t count = 0, version = 0;
  const char *const *names = nullptr;
  if (g_api.GetInstanceExtensions(&count, &names, &version) != XESS_RESULT_SUCCESS)
    return;
  for (uint32_t i = 0; i < count; ++i) instance.emplace_back(names[i]);
  api_version = std::max(api_version, version);
}

void XessDeviceExtensions(void *instance, void *physical_device, std::vector<std::string> &out) {
  if (!Load())
    return;
  uint32_t count = 0;
  const char *const *names = nullptr;
  if (g_api.GetDeviceExtensions(static_cast<VkInstance>(instance), static_cast<VkPhysicalDevice>(physical_device),
                                &count, &names) != XESS_RESULT_SUCCESS)
    return;
  for (uint32_t i = 0; i < count; ++i) out.emplace_back(names[i]);
}

bool XessDispatchLocked(plume::RenderDevice *device, plume::RenderCommandList *cmd, const UpscaleFrame &f) {
  if (!device || !cmd || !Load() || !EnsureContext(device, f))
    return false;
  struct Recorded {
    xess_context_handle_t context;
    xess_vk_execute_params_t params;
  } r = {};
  r.context = g_context;
  xess_vk_execute_params_t &p = r.params;
  p.colorTexture = View(device, f.color, f.color_width, f.color_height);
  p.velocityTexture = View(device, f.motion, f.render_width, f.render_height);
  p.depthTexture = View(device, f.depth, f.render_width, f.render_height);
  p.outputTexture = View(device, f.output, f.output_width, f.output_height);
  if (!p.colorTexture.imageView || !p.velocityTexture.imageView || !p.depthTexture.imageView ||
      !p.outputTexture.imageView)
    return false;
  p.jitterOffsetX = f.jitter_x;
  p.jitterOffsetY = f.jitter_y;
  p.exposureScale = 1.0f;
  p.resetHistory = f.reset ? 1u : 0u;
  p.inputWidth = f.render_width;
  p.inputHeight = f.render_height;
  // Recorded into Renut's stream and run on the real command buffer (as FSR, upscale_fsr.cpp).
  banjo::renut_gpu::record::RunOnReal(
      cmd,
      [](plume::RenderCommandList *real, const void *data) {
        Recorded rec;
        std::memcpy(&rec, data, sizeof(rec));
        auto *vk_cmd = static_cast<plume::VulkanCommandList *>(real);
        const xess_result_t rc = g_api.Execute(rec.context, vk_cmd->vk, &rec.params);
        vk_cmd->boundComputePipeline = VK_NULL_HANDLE;
        vk_cmd->activeComputePipelineLayout = nullptr;
        if (rc != XESS_RESULT_SUCCESS) {
          static uint32_t logged = 0;
          if (logged++ < 8)
            RGPU_WARN("XeSS: execute failed ({})", int(rc));
        }
      },
      &r, sizeof(r));
  return true;
}

void XessShutdown() {
  if (!g_module)
    return;
  DestroyRetired(true);
  if (g_context)
    g_api.DestroyContext(g_context);
  g_context = nullptr;
}

} // namespace renut::gpu

#else

#include <string>
#include <vector>

namespace renut::gpu {
void XessVulkanExtensions(std::vector<std::string> &, uint32_t &) {}
void XessDeviceExtensions(void *, void *, std::vector<std::string> &) {}
bool XessDispatchLocked(plume::RenderDevice *, plume::RenderCommandList *, const UpscaleFrame &) { return false; }
void XessShutdown() {}
} // namespace renut::gpu

#endif
