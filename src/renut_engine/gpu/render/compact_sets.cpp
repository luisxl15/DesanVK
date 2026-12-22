#include "renut_engine/gpu/render/compact_sets.h"

#include <cstdlib>
#include <cstring>
#include <unordered_map>

#include <plume_vulkan.h>

#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/video_internal.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/pipeline.h"

namespace renut::gpu {
namespace {

constexpr uint32_t kOpFunction = 54, kOpDecorate = 71;
constexpr uint32_t kBinding = 33, kDescriptorSet = 34;

// The decorations come before the first function.
template <typename F> void EachDecoration(uint32_t *words, size_t count, F &&fn) {
  for (size_t i = 5; i < count;) {
    const uint32_t length = words[i] >> 16, opcode = words[i] & 0xFFFF;
    if (!length || i + length > count || opcode == kOpFunction)
      return;
    if (opcode == kOpDecorate && length >= 4)
      fn(words[i + 1], words[i + 2], words[i + 3]);
    i += length;
  }
}

} // namespace

bool CompactDrawSets() {
  static const bool on = [] {
    if (!IsVulkan())
      return false;
    const auto *device = static_cast<const plume::VulkanDevice *>(State().device.get());
    const uint32_t limit = device->physicalDeviceProperties.limits.maxBoundDescriptorSets;
    bool compact = limit <= kSharedConstantsSet;
    if (const char *v = std::getenv("DESANVK_COMPACT_SETS"))
      compact = *v != '0';
    RGPU_INFO("Descriptor sets: the device binds {}, the draw layout uses {}", limit, compact ? 3 : 8);
    return compact;
  }();
  return on;
}

bool UsesDrawConstantSets(const void *spirv, size_t bytes) {
  std::vector<uint32_t> words(bytes / 4);
  std::memcpy(words.data(), spirv, words.size() * 4);
  bool found = false;
  EachDecoration(words.data(), words.size(), [&](uint32_t, uint32_t decoration, uint32_t &value) {
    found |= decoration == kDescriptorSet && value >= kVertexConstantsSet;
  });
  return found;
}

void CompactShaderSets(std::vector<uint8_t> &spirv) {
  auto *words = reinterpret_cast<uint32_t *>(spirv.data());
  const size_t count = spirv.size() / 4;
  std::unordered_map<uint32_t, uint32_t> constant_binding;  // variable -> binding in the constants' set
  EachDecoration(words, count, [&](uint32_t id, uint32_t decoration, uint32_t &value) {
    if (decoration != kDescriptorSet)
      return;
    if (value >= kVertexConstantsSet)
      constant_binding[id] = value - kVertexConstantsSet;
    value = plume::VulkanCompactSetIndex(value);
  });
  EachDecoration(words, count, [&](uint32_t id, uint32_t decoration, uint32_t &value) {
    if (decoration != kBinding)
      return;
    if (auto it = constant_binding.find(id); it != constant_binding.end())
      value = it->second;
  });
}

} // namespace renut::gpu
