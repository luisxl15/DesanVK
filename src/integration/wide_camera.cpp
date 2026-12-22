// Ultrawide in NBA Street: the world camera and the reflection camera get the screen's aspect ratio. Only these two
// addresses belong to the game; the wider image itself is the renderer's (RenderScale::aspect, render_scale.h).
// The vertical field of view does not change: the image shows more on the sides, and the game's object culling, made
// from the same matrix, follows.
#include <bit>
#include <cmath>
#include <cstring>

#include <rex/hook.h>
#include <rex/ppc.h>

#include "renut_engine/gpu/banjo_renut_select.h"

namespace renut::gpu { float ViewWidening(); }

REX_EXTERN(__imp__sub_821C5DB8);
REX_EXTERN(__imp__sub_821C5C38);

namespace {
constexpr float kGameAspect = 16.0f / 9.0f;

uint32_t ReadWord(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}
float ReadFloat(const uint8_t* p) { return std::bit_cast<float>(ReadWord(p)); }

// The cameras that get the screen's aspect: +4 (world) and +32 (reflection) of the table at 0x8259C280. The others
// (shadows, aspect 1) keep their own.
bool FollowsTheScreen(const uint8_t* base, uint32_t camera) {
  return camera && (camera == ReadWord(base + 0x8259C284u) || camera == ReadWord(base + 0x8259C2A0u));
}
}  // namespace

// Builds the projection: r3 camera, f1 vertical field of view, f2 aspect, f3 near, f4 far.
REX_HOOK_RAW(sub_821C5DB8) {
  if (::banjo::renut_gpu::Active() && ctx.f2.f64 > 1.7 && FollowsTheScreen(base, ctx.r3.u32))
    ctx.f2.f64 = kGameAspect * renut::gpu::ViewWidening();
  __imp__sub_821C5DB8(ctx, base);
}

// Places the camera (r3 camera, r4 matrix): if the aspect changed in the menu since the projection was built, builds it
// again.
REX_HOOK_RAW(sub_821C5C38) {
  const uint8_t* camera = base + ctx.r3.u32;
  const float aspect = ReadFloat(camera + 68);
  if (::banjo::renut_gpu::Active() && ReadWord(camera + 72) == 1 && aspect > 1.7f &&
      FollowsTheScreen(base, ctx.r3.u32) &&
      std::fabs(aspect - kGameAspect * renut::gpu::ViewWidening()) > 0.001f) {
    PPCContext c = ctx;
    c.f1.f64 = ReadFloat(camera + 64);
    c.f2.f64 = aspect;
    c.f3.f64 = ReadFloat(camera + 48);
    c.f4.f64 = ReadFloat(camera + 52);
    sub_821C5DB8(c, base);
  }
  __imp__sub_821C5C38(ctx, base);
}
