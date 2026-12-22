/**
 * @file    gpu/render/upscale_dlss.cpp
 * @brief   NBA: NVIDIA DLSS (super resolution) for the main view (upscale_provider.h), through NGX: the static NGX
 *          library in the executable, nvngx_dlss.dll beside it. Only RTX GPUs (tensor cores) have it; elsewhere NGX
 *          says the feature is unavailable and the next upscaler is used.
 *
 * NGX asks for four device extensions (VK_NVX_binary_import, VK_NVX_image_view_handle, VK_KHR_push_descriptor,
 * VK_EXT_buffer_device_address), given to plume before the device is made. It is initialised at the first use; the
 * feature is created on a command buffer, so in the recorded stream, as its evaluation. A new size makes a new feature;
 * the old one is released eight frames later.
 */
#include "renut_engine/gpu/render/upscale_provider.h"

#if defined(_WIN32) && defined(RENUT_HAS_DLSS)

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <plume_vulkan.h>

#include <nvsdk_ngx_defs_dlssg.h>
#include <nvsdk_ngx_helpers_dlssg_vk.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_vk.h>

#include "renut_engine/gpu/banjo_renut_record.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/upscale.h"

namespace renut::gpu {

namespace {

enum class State { kUnknown, kReady, kUnavailable };
State g_state = State::kUnknown;
bool g_sr_available = false, g_fg_available = false;
VkDevice g_device = VK_NULL_HANDLE;
NVSDK_NGX_Parameter *g_params = nullptr;  // the feature's parameters (created and evaluated with them)

// Touched only where the recorded stream runs (the feature is made on a command buffer).
NVSDK_NGX_Handle *g_feature = nullptr;
uint32_t g_feature_key[5] = {};
bool g_feature_failed = false;
struct Retired {
  NVSDK_NGX_Handle *feature;
  uint32_t frame;
};
std::vector<Retired> g_retired;

// The engine is ours, not one NGX knows: a project id of our own.
constexpr char kProjectId[] = "6c2f0b8e-1d4a-4f7e-9b3c-5a8d2e7f1c40";

NVSDK_NGX_PerfQuality_Value Quality(uint32_t render_w, uint32_t output_w) {
  const float ratio = float(output_w) / float(std::max(1u, render_w));
  if (ratio < 1.15f) return NVSDK_NGX_PerfQuality_Value_DLAA;
  if (ratio < 1.6f) return NVSDK_NGX_PerfQuality_Value_MaxQuality;
  if (ratio < 1.85f) return NVSDK_NGX_PerfQuality_Value_Balanced;
  if (ratio < 2.5f) return NVSDK_NGX_PerfQuality_Value_MaxPerf;
  return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
}

bool Initialise(plume::RenderDevice *device) {
  if (g_state != State::kUnknown)
    return g_state == State::kReady;
  g_state = State::kUnavailable;
  auto *vk_device = static_cast<plume::VulkanDevice *>(device);
  NVSDK_NGX_Result rc = NVSDK_NGX_VULKAN_Init_with_ProjectID(
      kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", L"logs", vk_device->renderInterface->instance,
      vk_device->physicalDevice, vk_device->vk, vkGetInstanceProcAddr, vkGetDeviceProcAddr);
  if (NVSDK_NGX_FAILED(rc)) {
    RGPU_WARN("DLSS: NGX did not start (0x{:08X}); the next upscaler is used", uint32_t(rc));
    return false;
  }
  g_device = vk_device->vk;
  NVSDK_NGX_Parameter *caps = nullptr;
  int available = 0, needs_driver = 0, fg_available = 0;
  if (!NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetCapabilityParameters(&caps)) && caps) {
    NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_SuperSampling_Available, &available);
    NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needs_driver);
    NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_FrameGeneration_Available, &fg_available);
    NVSDK_NGX_VULKAN_DestroyParameters(caps);
  }
  g_sr_available = available != 0;
  g_fg_available = fg_available != 0;  // RTX 40 and later
  if (!available && !fg_available) {
    RGPU_WARN("DLSS: not available on this GPU{} (it needs an RTX card); the next upscaler is used",
              needs_driver ? " with this driver" : "");
    NVSDK_NGX_VULKAN_Shutdown1(g_device);
    return false;
  }
  if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_AllocateParameters(&g_params)) || !g_params) {
    RGPU_WARN("DLSS: no NGX parameters; the next upscaler is used");
    NVSDK_NGX_VULKAN_Shutdown1(g_device);
    return false;
  }
  g_state = State::kReady;
  RGPU_INFO("DLSS: NGX ready (super resolution {}, frame generation {})", g_sr_available ? "yes" : "no",
            g_fg_available ? "yes" : "no");
  return true;
}

NVSDK_NGX_Resource_VK Resource(plume::RenderDevice *device, plume::RenderTexture *texture, uint32_t width,
                               uint32_t height, bool write) {
  return NVSDK_NGX_Create_ImageView_Resource_VK(reinterpret_cast<VkImageView>(UpscaleImageViewLocked(device, texture)),
                                                reinterpret_cast<VkImage>(UpscaleImage(texture)),
                                                {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
                                                VkFormat(UpscaleImageFormat(texture)), width, height, write);
}

struct Recorded {
  NVSDK_NGX_Resource_VK color, depth, motion, output;
  uint32_t render_w, render_h, output_w, output_h, frame;
  float jitter_x, jitter_y, frame_ms;
  int reset;
};

void Run(plume::RenderCommandList *real, const void *data) {
  Recorded r;
  std::memcpy(&r, data, sizeof(r));
  auto *vk_cmd = static_cast<plume::VulkanCommandList *>(real);
  for (size_t i = 0; i < g_retired.size();) {
    if (r.frame - g_retired[i].frame >= 8) {
      NVSDK_NGX_VULKAN_ReleaseFeature(g_retired[i].feature);
      g_retired[i] = g_retired.back();
      g_retired.pop_back();
    } else {
      ++i;
    }
  }
  const NVSDK_NGX_PerfQuality_Value quality = Quality(r.render_w, r.output_w);
  const uint32_t key[5] = {r.render_w, r.render_h, r.output_w, r.output_h, uint32_t(quality)};
  if (!g_feature || std::memcmp(key, g_feature_key, sizeof(key)) != 0) {
    if (g_feature_failed)
      return;
    if (g_feature)
      g_retired.push_back({g_feature, r.frame});
    g_feature = nullptr;
    NVSDK_NGX_DLSS_Create_Params create = {};
    create.Feature.InWidth = r.render_w;
    create.Feature.InHeight = r.render_h;
    create.Feature.InTargetWidth = r.output_w;
    create.Feature.InTargetHeight = r.output_h;
    create.Feature.InPerfQualityValue = quality;
    // 8-bit gamma colour; vectors at the render size, unjittered; depth z/w, inverted (1 near).
    create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
    const NVSDK_NGX_Result rc = NGX_VULKAN_CREATE_DLSS_EXT(vk_cmd->vk, 1, 1, &g_feature, g_params, &create);
    if (NVSDK_NGX_FAILED(rc) || !g_feature) {
      RGPU_WARN("DLSS: feature creation failed (0x{:08X})", uint32_t(rc));
      g_feature = nullptr;
      g_feature_failed = true;
      return;
    }
    std::memcpy(g_feature_key, key, sizeof(key));
    RGPU_INFO("DLSS: {}x{} -> {}x{} (quality {})", r.render_w, r.render_h, r.output_w, r.output_h, int(quality));
  }
  NVSDK_NGX_VK_DLSS_Eval_Params eval = {};
  eval.Feature.pInColor = &r.color;
  eval.Feature.pInOutput = &r.output;
  eval.pInDepth = &r.depth;
  eval.pInMotionVectors = &r.motion;
  eval.InJitterOffsetX = r.jitter_x;
  eval.InJitterOffsetY = r.jitter_y;
  eval.InRenderSubrectDimensions = {r.render_w, r.render_h};
  eval.InReset = r.reset;
  eval.InMVScaleX = float(r.render_w);  // the vectors are in UV
  eval.InMVScaleY = float(r.render_h);
  eval.InPreExposure = 1.0f;
  eval.InExposureScale = 1.0f;
  eval.InFrameTimeDeltaInMsec = r.frame_ms;
  const NVSDK_NGX_Result rc = NGX_VULKAN_EVALUATE_DLSS_EXT(vk_cmd->vk, g_feature, g_params, &eval);
  vk_cmd->boundComputePipeline = VK_NULL_HANDLE;
  vk_cmd->activeComputePipelineLayout = nullptr;
  if (NVSDK_NGX_FAILED(rc)) {
    static uint32_t logged = 0;
    if (logged++ < 8)
      RGPU_WARN("DLSS: evaluation failed (0x{:08X})", uint32_t(rc));
  }
}

} // namespace

void DlssVulkanExtensions(std::vector<std::string> &instance) {
  unsigned int instance_count = 0, device_count = 0;
  const char **instance_names = nullptr, **device_names = nullptr;
  if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_RequiredExtensions(&instance_count, &instance_names, &device_count,
                                                           &device_names)))
    return;
  for (unsigned int i = 0; i < instance_count; ++i) instance.emplace_back(instance_names[i]);
}

void DlssDeviceExtensions(void *, void *, std::vector<std::string> &out) {
  unsigned int instance_count = 0, device_count = 0;
  const char **instance_names = nullptr, **device_names = nullptr;
  if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_RequiredExtensions(&instance_count, &instance_names, &device_count,
                                                           &device_names)))
    return;
  for (unsigned int i = 0; i < device_count; ++i) out.emplace_back(device_names[i]);
}

bool DlssDispatchLocked(plume::RenderDevice *device, plume::RenderCommandList *cmd, const UpscaleFrame &f) {
  if (!device || !cmd || g_feature_failed || !Initialise(device) || !g_sr_available)
    return false;
  Recorded r = {};
  r.color = Resource(device, f.color, f.color_width, f.color_height, false);
  r.depth = Resource(device, f.depth, f.render_width, f.render_height, false);
  r.motion = Resource(device, f.motion, f.render_width, f.render_height, false);
  r.output = Resource(device, f.output, f.output_width, f.output_height, true);
  if (!r.color.Resource.ImageViewInfo.ImageView || !r.output.Resource.ImageViewInfo.ImageView)
    return false;
  r.render_w = f.render_width;
  r.render_h = f.render_height;
  r.output_w = f.output_width;
  r.output_h = f.output_height;
  r.frame = UpscaleFrameIndex();
  r.jitter_x = f.jitter_x;
  r.jitter_y = f.jitter_y;
  r.frame_ms = f.frame_ms;
  r.reset = f.reset ? 1 : 0;
  banjo::renut_gpu::record::RunOnReal(cmd, &Run, &r, sizeof(r));
  return true;
}

// Frame generation (DLSS-G, frame_gen.h): its own feature and parameters, made on a command buffer as the upscaler's.
namespace {
NVSDK_NGX_Parameter *g_fg_params = nullptr;
NVSDK_NGX_Handle *g_fg_feature = nullptr;
uint32_t g_fg_key[5] = {};
bool g_fg_failed = false;

struct FrameGenRecorded {
  NVSDK_NGX_Resource_VK backbuffer, depth, motion, output;
  uint32_t width, height, render_w, render_h, format, frame;
  NVSDK_NGX_DLSSG_Opt_Eval_Params opt;
};

void RunFrameGen(plume::RenderCommandList *real, const void *data) {
  auto *r = static_cast<FrameGenRecorded *>(std::malloc(sizeof(FrameGenRecorded)));
  std::memcpy(static_cast<void *>(r), data, sizeof(FrameGenRecorded));
  auto *vk_cmd = static_cast<plume::VulkanCommandList *>(real);
  const uint32_t key[5] = {r->width, r->height, r->render_w, r->render_h, r->format};
  if (!g_fg_feature || std::memcmp(key, g_fg_key, sizeof(key)) != 0) {
    if (g_fg_feature)
      g_retired.push_back({g_fg_feature, r->frame});
    g_fg_feature = nullptr;
    NVSDK_NGX_DLSSG_Create_Params create = {};
    create.Width = r->width;
    create.Height = r->height;
    create.NativeBackbufferFormat = r->format;
    create.RenderWidth = r->render_w;
    create.RenderHeight = r->render_h;
    const NVSDK_NGX_Result rc = NGX_VK_CREATE_DLSSG(vk_cmd->vk, 1, 1, &g_fg_feature, g_fg_params, &create);
    if (NVSDK_NGX_FAILED(rc) || !g_fg_feature) {
      RGPU_WARN("DLSS frame generation: feature creation failed (0x{:08X})", uint32_t(rc));
      g_fg_feature = nullptr;
      g_fg_failed = true;
      std::free(r);
      return;
    }
    std::memcpy(g_fg_key, key, sizeof(key));
    RGPU_INFO("DLSS frame generation: {}x{} (vectors {}x{})", r->width, r->height, r->render_w, r->render_h);
  }
  NVSDK_NGX_VK_DLSSG_Eval_Params eval = {};
  eval.pBackbuffer = &r->backbuffer;
  eval.pDepth = &r->depth;
  eval.pMVecs = &r->motion;
  eval.pOutputInterpFrame = &r->output;
  const NVSDK_NGX_Result rc = NGX_VK_EVALUATE_DLSSG(vk_cmd->vk, g_fg_feature, g_fg_params, &eval, &r->opt);
  vk_cmd->boundComputePipeline = VK_NULL_HANDLE;
  vk_cmd->activeComputePipelineLayout = nullptr;
  if (NVSDK_NGX_FAILED(rc)) {
    static uint32_t logged = 0;
    if (logged++ < 8)
      RGPU_WARN("DLSS frame generation: evaluation failed (0x{:08X})", uint32_t(rc));
  }
  std::free(r);
}

// The D3D perspective (row vectors, left-handed, z 0..1) of a vertical field of view, and its inverse.
void Perspective(float fov_y, float aspect, float zn, float zf, float out[4][4]) {
  std::memset(out, 0, sizeof(float) * 16);
  const float y = 1.0f / std::tan(fov_y * 0.5f);
  out[0][0] = y / aspect;
  out[1][1] = y;
  out[2][2] = zf / (zf - zn);
  out[2][3] = 1.0f;
  out[3][2] = -zn * zf / (zf - zn);
}

void InversePerspective(const float p[4][4], float out[4][4]) {
  // x' = x p00, y' = y p11, z' = z p22 + p32, w' = z.
  std::memset(out, 0, sizeof(float) * 16);
  out[0][0] = 1.0f / p[0][0];
  out[1][1] = 1.0f / p[1][1];
  out[3][2] = 1.0f;
  out[2][3] = 1.0f / p[3][2];
  out[3][3] = -p[2][2] / p[3][2];
}

} // namespace

bool DlssFrameGenLocked(plume::RenderDevice *device, plume::RenderCommandList *cmd, const FrameGenFrame &f) {
  if (!device || !cmd || g_fg_failed || !Initialise(device) || !g_fg_available)
    return false;
  if (!g_fg_params && (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_AllocateParameters(&g_fg_params)) || !g_fg_params)) {
    g_fg_failed = true;
    return false;
  }
  auto *r = new FrameGenRecorded{};
  r->backbuffer = Resource(device, f.present_color, f.width, f.height, false);
  r->depth = Resource(device, f.depth, f.render_width, f.render_height, false);
  r->motion = Resource(device, f.motion, f.render_width, f.render_height, false);
  r->output = Resource(device, f.output, f.width, f.height, true);
  r->width = f.width;
  r->height = f.height;
  r->render_w = f.render_width;
  r->render_h = f.render_height;
  r->format = UpscaleImageFormat(f.present_color);
  r->frame = UpscaleFrameIndex();
  NVSDK_NGX_DLSSG_Opt_Eval_Params &o = r->opt;
  o.multiFrameCount = 1;
  o.multiFrameIndex = 1;
  Perspective(f.fov_y, f.aspect, f.camera_near, f.camera_far, o.cameraViewToClip);
  InversePerspective(o.cameraViewToClip, o.clipToCameraView);
  for (int i = 0; i < 4; ++i) o.clipToLensClip[i][i] = 1.0f;
  std::memcpy(o.clipToPrevClip, f.clip_to_prev, sizeof(o.clipToPrevClip));
  std::memcpy(o.prevClipToClip, f.prev_to_clip, sizeof(o.prevClipToClip));
  o.jitterOffset[0] = f.jitter_x;
  o.jitterOffset[1] = f.jitter_y;
  o.mvecScale[0] = 1.0f;  // the vectors are in UV already
  o.mvecScale[1] = 1.0f;
  std::memcpy(o.cameraPos, f.camera_pos, sizeof(o.cameraPos));
  std::memcpy(o.cameraUp, f.camera_up, sizeof(o.cameraUp));
  std::memcpy(o.cameraRight, f.camera_right, sizeof(o.cameraRight));
  std::memcpy(o.cameraFwd, f.camera_forward, sizeof(o.cameraFwd));
  o.cameraNear = f.camera_near;
  o.cameraFar = f.camera_far;
  o.cameraFOV = f.fov_y;
  o.cameraAspectRatio = f.aspect;
  o.colorBuffersHDR = false;
  o.depthInverted = true;
  o.cameraMotionIncluded = true;
  o.reset = f.reset;
  o.menuDetectionEnabled = true;
  o.mvecsSubrectSize = {f.render_width, f.render_height};
  o.depthSubrectSize = {f.render_width, f.render_height};
  banjo::renut_gpu::record::RunOnReal(cmd, &RunFrameGen, r, sizeof(*r));
  delete r;
  return true;
}

void DlssShutdown() {
  if (g_state != State::kReady)
    return;
  banjo::renut_gpu::record::Drain();
  for (const Retired &r : g_retired) NVSDK_NGX_VULKAN_ReleaseFeature(r.feature);
  g_retired.clear();
  if (g_feature)
    NVSDK_NGX_VULKAN_ReleaseFeature(g_feature);
  g_feature = nullptr;
  if (g_params)
    NVSDK_NGX_VULKAN_DestroyParameters(g_params);
  g_params = nullptr;
  NVSDK_NGX_VULKAN_Shutdown1(g_device);
  g_state = State::kUnknown;
}

} // namespace renut::gpu

#else

#include <string>
#include <vector>

namespace renut::gpu {
void DlssVulkanExtensions(std::vector<std::string> &) {}
void DlssDeviceExtensions(void *, void *, std::vector<std::string> &) {}
bool DlssDispatchLocked(plume::RenderDevice *, plume::RenderCommandList *, const UpscaleFrame &) { return false; }
bool DlssFrameGenLocked(plume::RenderDevice *, plume::RenderCommandList *, const FrameGenFrame &) { return false; }
void DlssShutdown() {}
} // namespace renut::gpu

#endif
