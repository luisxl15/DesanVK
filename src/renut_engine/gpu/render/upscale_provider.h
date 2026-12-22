/**
 * @file    gpu/render/upscale_provider.h
 * @brief   NBA: one frame of the main view's temporal upscale, as the three providers take it (upscale_fsr.cpp,
 *          upscale_xess.cpp, upscale_dlss.cpp). Vulkan on Windows only; elsewhere they say no.
 */
#pragma once

#include <cstdint>

namespace plume {
struct RenderDevice;
struct RenderCommandList;
struct RenderTexture;
} // namespace plume

namespace renut::gpu {

// The inputs are in SHADER_READ, the output (R16G16B16A16 float, storage) in GENERAL.
struct UpscaleFrame {
  plume::RenderTexture *color = nullptr;   // the main view's target (the render size at its top left)
  uint32_t color_width = 0, color_height = 0;
  plume::RenderTexture *depth = nullptr;   // R32F, z/w
  plume::RenderTexture *motion = nullptr;  // RG16F, UV, previous - current
  plume::RenderTexture *output = nullptr;
  uint32_t render_width = 0, render_height = 0, output_width = 0, output_height = 0;
  float jitter_x = 0.0f, jitter_y = 0.0f;  // render pixels, x right, y down
  float frame_ms = 16.7f;
  float sharpness = 0.0f;
  float camera_near = 0.1f, camera_far = 10000.0f, fov_y = 1.0f;
  bool reset = false;
  bool fsr4 = false;  // FSR: FSR 4 (desanvk_fsr4.dll) first, FSR 3.1 where it has no network for the GPU
};

// Each records its upscale into 'cmd': false when it is unavailable (no library, an unsupported GPU, not Vulkan) or
// failed; the caller then tries the next.
bool FsrDispatchLocked(plume::RenderDevice *device, plume::RenderCommandList *cmd, const UpscaleFrame &frame);
bool XessDispatchLocked(plume::RenderDevice *device, plume::RenderCommandList *cmd, const UpscaleFrame &frame);
bool DlssDispatchLocked(plume::RenderDevice *device, plume::RenderCommandList *cmd, const UpscaleFrame &frame);
void FsrShutdown();
void XessShutdown();
void DlssShutdown();

// Before the Vulkan instance is created: the instance and device extensions (and the Vulkan version) XeSS and DLSS
// ask for, given to plume (plume::SetVulkanExtraExtensions), from the libraries beside the executable.
void RequestUpscalerVulkanExtensions();

} // namespace renut::gpu

namespace renut::gpu {
// For XeSS and DLSS, which take image views: a VkImageView (as a pointer) of the texture's first level and layer, in
// its own format, destroyed eight frames later (after the GPU has used it). nullptr off Vulkan.
void *UpscaleImageViewLocked(plume::RenderDevice *device, plume::RenderTexture *texture);
// The texture's VkImage and VkFormat (as integers).
void *UpscaleImage(plume::RenderTexture *texture);
uint32_t UpscaleImageFormat(plume::RenderTexture *texture);
} // namespace renut::gpu

namespace renut::gpu {

// One generated frame (frame_gen.h): between the previous frame presented and this one, from this frame's depth and
// motion vectors (the main view's, at the render size). The present colour and the inputs are in SHADER_READ, the
// output (same size and format as the present colour, storage) in GENERAL.
struct FrameGenFrame {
  plume::RenderTexture *present_color = nullptr;
  plume::RenderTexture *hudless = nullptr;  // the presented frame before its HUD, same size and format; null: none
  plume::RenderTexture *output = nullptr;
  uint32_t width = 0, height = 0;
  plume::RenderTexture *depth = nullptr;   // R32F, z/w
  plume::RenderTexture *motion = nullptr;  // RG16F, UV, previous - current
  uint32_t render_width = 0, render_height = 0;
  float jitter_x = 0.0f, jitter_y = 0.0f;
  float frame_ms = 16.7f;
  bool reset = false;
  uint64_t frame_id = 0;  // +1 a generated frame
  uint32_t object_draws = 0;  // draws with their own vectors sought this frame (a check: frame_gen.cpp, DESANVK_FG_DUMP)
  // Row vectors (clip' = clip M): this frame's clip space to the previous frame's, and back.
  float clip_to_prev[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  float prev_to_clip[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  // The camera, from the inverse of its view-projection (world units).
  float camera_pos[3] = {}, camera_up[3] = {0, 1, 0}, camera_right[3] = {1, 0, 0}, camera_forward[3] = {0, 0, 1};
  float camera_near = 0.1f, camera_far = 10000.0f, fov_y = 1.0f, aspect = 16.0f / 9.0f;
};

// Each records a generated frame into 'cmd': false when unavailable or failed (the caller tries the next, or presents
// only the real frame).
bool FsrFrameGenLocked(plume::RenderDevice *device, plume::RenderCommandList *cmd, const FrameGenFrame &frame);
bool DlssFrameGenLocked(plume::RenderDevice *device, plume::RenderCommandList *cmd, const FrameGenFrame &frame);

// The texture's plume format (Vulkan textures keep their description).
uint32_t UpscaleTextureRenderFormat(plume::RenderTexture *texture);

} // namespace renut::gpu
