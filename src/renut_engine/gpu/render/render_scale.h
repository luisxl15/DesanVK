/**
 * @file    gpu/render/render_scale.h
 * @brief   Render resolution: host pixels per guest pixel.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace renut::gpu {

// Host pixels per guest pixel of a render target, and of what resolves from
// it, as one of a fixed set of ratios: the render resolutions
// (renut_resolution: 1x, 480p, 1080p, 1440p, 4K) and the targets that render
// finer than the rest (graphics_options.h: shadow maps at 4x, ambient
// occlusion at twice the resolution: 4/3, 6x). Code 0 is 1x, the scale of all
// content that is not rendered (guest textures). Shaders get the code in the
// descriptor index (kResolutionScaleShift) and have the same factors
// (renutTextureScale in shader_common.h).
// MGR package ABI: code 6 is half resolution (360p), replacing Banjo's unused 6x.
// NBA: codes 5 and 7 are 5/4 (900p) and 3/4 (540p), replacing 4x and 4/3 (shadow/AO maps another game drew finer;
// NBA's SurfaceRenderScale never uses them). The shader's renutTextureScale table uses the same codes: changing one
// means generating out/shaders/shader_cache.cpp again.
struct RenderScale {
  static constexpr uint32_t kCount = 8;
  static constexpr uint32_t kNumerators[kCount] = {1, 2, 3, 2, 3, 5, 1, 3};
  static constexpr uint32_t kDenominators[kCount] = {1, 3, 2, 1, 1, 4, 2, 4};

  uint32_t code = 0;
  // NBA (ultrawide): the shape of the image a 1280x720 target stands for, width << 16 | height (64:27, 32:9...), 0 for
  // the game's 16:9. The game keeps its 1280 guest pixels across; the host has more of them on the X axis only, so X
  // goes through FactorX / CoordX / SizeX. The shaders' code stays the Y one: they sample by normalised coordinates.
  uint32_t aspect = 0;

  float Factor() const { return float(kNumerators[code]) / float(kDenominators[code]); }
  // How much wider than 16:9 (1 at 16:9).
  float Widening() const {
    return aspect ? float(aspect >> 16) * 9.0f / (float(aspect & 0xFFFF) * 16.0f) : 1.0f;
  }
  float FactorX() const { return Factor() * Widening(); }
  int32_t CoordX(int32_t guest) const {
    if (!aspect)
      return Coord(guest);
    return int32_t(std::lround(double(guest) * kNumerators[code] * (aspect >> 16) * 9.0 /
                               (double(kDenominators[code]) * (aspect & 0xFFFF) * 16.0)));
  }
  uint32_t SizeX(uint32_t guest) const { return std::max<uint32_t>(uint32_t(CoordX(int32_t(guest))), 1u); }
  bool operator==(const RenderScale &) const = default;

  // A guest pixel edge in host pixels, to the nearest: rects that share an
  // edge in guest pixels share it in host pixels.
  int32_t Coord(int32_t guest) const {
    return int32_t(std::lround(double(guest) * kNumerators[code] / kDenominators[code]));
  }

  // A guest size in host pixels, 1 at least.
  uint32_t Size(uint32_t guest) const {
    return std::max<uint32_t>(uint32_t(Coord(int32_t(guest))), 1u);
  }

  // The scale of ratio numerator / denominator, if it is one of them.
  static bool FromRatio(uint32_t numerator, uint32_t denominator, RenderScale &out) {
    for (uint32_t c = 0; c < kCount; ++c) {
      if (uint64_t(numerator) * kDenominators[c] == uint64_t(kNumerators[c]) * denominator) {
        out.code = c;
        return true;
      }
    }
    return false;
  }

  // This scale times 'multiplier', or this one when that is not among them.
  RenderScale Times(uint32_t multiplier) const {
    RenderScale out = *this;
    FromRatio(kNumerators[code] * multiplier, kDenominators[code], out);
    return out;
  }
};

} // namespace renut::gpu
