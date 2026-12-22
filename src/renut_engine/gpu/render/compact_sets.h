// NBA: the draw layout with 3 descriptor sets instead of 8, for drivers whose maxBoundDescriptorSets is lower (Vulkan
// only guarantees 4). The texture tables (sets 0, 1, 2 and 4) are the same set, and the constants (5 to 7) become
// three dynamic bindings of a single one. The rest of Renut keeps speaking of sets 0 to 7: plume translates the
// numbers when recording (VulkanPipelineLayout::compactDraw), and the shaders are rewritten here.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace renut::gpu {

// By the device's limit; DESANVK_COMPACT_SETS=1 or 0 forces it. Needs the device already created.
bool CompactDrawSets();

// Rewrites the sets of a SPIR-V made for the draw layout. Only when CompactDrawSets().
void CompactShaderSets(std::vector<uint8_t> &spirv);

// Whether the SPIR-V uses the constants' sets, which only the draw layout has.
bool UsesDrawConstantSets(const void *spirv, size_t bytes);

} // namespace renut::gpu
