/**
 * @file    gpu/render/upscale_provider.cpp
 * @brief   NBA: what XeSS and DLSS share (upscale_provider.h): the Vulkan extensions they ask plume for, and the
 *          image views they take.
 */
#include "renut_engine/gpu/render/upscale_provider.h"

#include "renut_engine/gpu/render/upscale.h"

#if defined(_WIN32) && (defined(RENUT_HAS_XESS) || defined(RENUT_HAS_DLSS) || defined(RENUT_HAS_FFX))

#include <vector>

#include <plume_vulkan.h>

#include "renut_engine/gpu/log.h"

namespace renut::gpu {

namespace {
constexpr uint32_t kViewFrames = 8;
struct ViewRing {
  uint32_t frame[kViewFrames] = {};
  std::vector<VkImageView> views[kViewFrames];
  VkDevice device = VK_NULL_HANDLE;
};
ViewRing g_views;
} // namespace

void *UpscaleImageViewLocked(plume::RenderDevice *device, plume::RenderTexture *texture) {
  if (!device || !texture)
    return nullptr;
  auto *vk_device = static_cast<plume::VulkanDevice *>(device);
  auto *vk_texture = static_cast<plume::VulkanTexture *>(texture);
  const uint32_t frame = UpscaleFrameIndex();
  const uint32_t slot = frame % kViewFrames;
  g_views.device = vk_device->vk;
  if (g_views.frame[slot] != frame) {
    for (VkImageView v : g_views.views[slot]) vkDestroyImageView(vk_device->vk, v, nullptr);
    g_views.views[slot].clear();
    g_views.frame[slot] = frame;
  }
  VkImageViewCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  info.image = vk_texture->vk;
  info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  info.format = vk_texture->imageFormat;
  info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  VkImageView view = VK_NULL_HANDLE;
  if (vkCreateImageView(vk_device->vk, &info, nullptr, &view) != VK_SUCCESS)
    return nullptr;
  g_views.views[slot].push_back(view);
  return reinterpret_cast<void *>(view);
}

void *UpscaleImage(plume::RenderTexture *texture) {
  return texture ? reinterpret_cast<void *>(static_cast<plume::VulkanTexture *>(texture)->vk) : nullptr;
}

uint32_t UpscaleImageFormat(plume::RenderTexture *texture) {
  return texture ? uint32_t(static_cast<plume::VulkanTexture *>(texture)->imageFormat) : 0u;
}

uint32_t UpscaleTextureRenderFormat(plume::RenderTexture *texture) {
  return texture ? uint32_t(static_cast<plume::VulkanTexture *>(texture)->desc.format) : 0u;
}

// Each provider's part (upscale_xess.cpp, upscale_dlss.cpp).
void XessVulkanExtensions(std::vector<std::string> &instance, uint32_t &api_version);
void XessDeviceExtensions(void *instance, void *physical_device, std::vector<std::string> &out);
void DlssVulkanExtensions(std::vector<std::string> &instance);
void DlssDeviceExtensions(void *instance, void *physical_device, std::vector<std::string> &out);

void RequestUpscalerVulkanExtensions() {
  plume::VulkanExtraExtensions extra;
  XessVulkanExtensions(extra.instance, extra.apiVersion);
  DlssVulkanExtensions(extra.instance);
  extra.device = [](void *instance, void *physical_device, std::vector<std::string> &out) {
    XessDeviceExtensions(instance, physical_device, out);
    DlssDeviceExtensions(instance, physical_device, out);
    // FSR 3.1's shaders declare the compute shader derivatives where the device has them.
    out.emplace_back("VK_KHR_compute_shader_derivatives");
  };
  std::string names;
  for (const std::string &n : extra.instance) names += " " + n;
  RGPU_INFO("Upscalers ask for Vulkan {}.{} and instance extensions:{}", VK_API_VERSION_MAJOR(extra.apiVersion),
            VK_API_VERSION_MINOR(extra.apiVersion), names.empty() ? " none" : names);
  plume::SetVulkanExtraExtensions(extra);
}

} // namespace renut::gpu

#else

namespace renut::gpu {
void *UpscaleImageViewLocked(plume::RenderDevice *, plume::RenderTexture *) { return nullptr; }
void *UpscaleImage(plume::RenderTexture *) { return nullptr; }
uint32_t UpscaleImageFormat(plume::RenderTexture *) { return 0; }
uint32_t UpscaleTextureRenderFormat(plume::RenderTexture *) { return 0; }
void RequestUpscalerVulkanExtensions() {}
} // namespace renut::gpu

#endif
