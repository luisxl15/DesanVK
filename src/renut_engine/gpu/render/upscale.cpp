/**
 * @file    gpu/render/upscale.cpp
 * @brief   NBA: see upscale.h.
 */
#include "renut_engine/gpu/render/upscale.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include <rex/cvar.h>

#include "renut_engine/gpu/backend/gpu_profile.h"
#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/draw.h"
#include "renut_engine/gpu/render/surfaces.h"
#include "renut_engine/gpu/render/textures.h"
#include "renut_engine/gpu/render/frame_gen.h"
#include "renut_engine/gpu/render/upscale_provider.h"

REXCVAR_DEFINE_STRING(renut_upscaler, "off", "Nuts&Bolts/Graphics",
                      "NBA: the main 3D view drawn at a lower resolution and upscaled: off, bilinear (a test of the "
                      "path, no antialiasing), fsr (AMD FSR 3.1), fsr4 (AMD FSR 4, its INT8 networks on other GPUs; FSR 3.1 "
                      "where none runs), dlss (NVIDIA DLSS), xess (Intel XeSS)");
REXCVAR_DEFINE_DOUBLE(renut_upscale_sharpness, 0.3, "Nuts&Bolts/Graphics",
                      "NBA: the temporal upscalers' sharpening, 0 (off) to 1");
REXCVAR_DEFINE_STRING(renut_antialiasing, "msaa4", "Nuts&Bolts/Graphics",
                      "NBA: the main 3D view's antialiasing with no renut_upscaler: off, msaa2, msaa4 (the game's), "
                      "msaa8 (where the GPU has it; the most it has below), fxaa, smaa, or an upscaler's own antialiasing at the native "
                      "resolution: fsr, fsr4, xess, dlss (DLAA). With renut_upscaler on, the upscaler's");
REXCVAR_DEFINE_STRING(renut_upscale_aa, "off", "Nuts&Bolts/Graphics",
                      "NBA: antialiasing over the temporal upscaler's output: off, fxaa, smaa (renut_antialiasing "
                      "applies with no upscaler only)");
REXCVAR_DEFINE_STRING(renut_upscale_quality, "quality", "Nuts&Bolts/Graphics",
                      "NBA: the upscaler's input resolution: native (antialiasing only), quality (1/1.5), balanced "
                      "(1/1.7), performance (1/2), ultra_performance (1/3); the nearest scale Renut has");

namespace renut::gpu {

namespace {

bool g_latched = false;
// The options the current mode was made from (LatchUpscaleOptionsLocked compares them each frame).
std::string g_opt_upscaler, g_opt_quality, g_opt_aa;
uint32_t g_samples_override = 0;
uint32_t g_failed_frames = 0;  // consecutive ones in which no temporal upscaler ran (NextJitter)
bool g_reset_history = false;  // the mode changed: the temporal upscaler starts over
UpscalerKind g_kind = UpscalerKind::kOff;
UpscalerKind g_ran = UpscalerKind::kOff;  // the temporal one that really ran in the last frame (DLSS falls back to FSR without an RTX)
RenderScale g_output, g_input;
uint64_t g_frame = 1;
// The destination written this frame, and the frame.
uint32_t g_written_va = 0;
uint64_t g_written_frame = 0;
uint32_t g_phases = 8;
float g_jitter[2] = {};

// Shader hash -> kViewProjMatrix's register (-1: none). Filled on the threads that create shaders, read on the render
// thread.
std::mutex g_viewproj_mutex;
std::unordered_map<uint64_t, int> g_viewproj_register;
std::unordered_map<uint64_t, int> g_ball_register;  // kBallMatrix (ball_vso: world = model x B, then x VP)

// The frame's camera candidates (a few cameras at most: the view's and, say, a reflection's) and their draw counts.
struct CameraVote {
  float rows[16];
  uint32_t draws;
};
CameraVote g_votes[4];
float g_depth_range[2] = {0.0f, 1.0f};  // the main view's viewport depth range (stored = min + (max - min) z/w)
uint32_t g_vote_count = 0;
float g_camera[2][16];  // [0] this frame's (after the vote), [1] the previous frame's
bool g_camera_valid[2] = {};

HostSurface *g_main_depth = nullptr;
uint32_t g_motion_slot = ~0u;
uint64_t g_motion_frame = 0;

// Row-vector 4x4 (clip = p M): the inverse by cofactors, in double. False when singular.
bool Inverse(const float m[16], double out[16]) {
  double a[16];
  for (int i = 0; i < 16; ++i) a[i] = m[i];
  double inv[16];
  inv[0] = a[5]*a[10]*a[15]-a[5]*a[11]*a[14]-a[9]*a[6]*a[15]+a[9]*a[7]*a[14]+a[13]*a[6]*a[11]-a[13]*a[7]*a[10];
  inv[4] = -a[4]*a[10]*a[15]+a[4]*a[11]*a[14]+a[8]*a[6]*a[15]-a[8]*a[7]*a[14]-a[12]*a[6]*a[11]+a[12]*a[7]*a[10];
  inv[8] = a[4]*a[9]*a[15]-a[4]*a[11]*a[13]-a[8]*a[5]*a[15]+a[8]*a[7]*a[13]+a[12]*a[5]*a[11]-a[12]*a[7]*a[9];
  inv[12] = -a[4]*a[9]*a[14]+a[4]*a[10]*a[13]+a[8]*a[5]*a[14]-a[8]*a[6]*a[13]-a[12]*a[5]*a[10]+a[12]*a[6]*a[9];
  inv[1] = -a[1]*a[10]*a[15]+a[1]*a[11]*a[14]+a[9]*a[2]*a[15]-a[9]*a[3]*a[14]-a[13]*a[2]*a[11]+a[13]*a[3]*a[10];
  inv[5] = a[0]*a[10]*a[15]-a[0]*a[11]*a[14]-a[8]*a[2]*a[15]+a[8]*a[3]*a[14]+a[12]*a[2]*a[11]-a[12]*a[3]*a[10];
  inv[9] = -a[0]*a[9]*a[15]+a[0]*a[11]*a[13]+a[8]*a[1]*a[15]-a[8]*a[3]*a[13]-a[12]*a[1]*a[11]+a[12]*a[3]*a[9];
  inv[13] = a[0]*a[9]*a[14]-a[0]*a[10]*a[13]-a[8]*a[1]*a[14]+a[8]*a[2]*a[13]+a[12]*a[1]*a[10]-a[12]*a[2]*a[9];
  inv[2] = a[1]*a[6]*a[15]-a[1]*a[7]*a[14]-a[5]*a[2]*a[15]+a[5]*a[3]*a[14]+a[13]*a[2]*a[7]-a[13]*a[3]*a[6];
  inv[6] = -a[0]*a[6]*a[15]+a[0]*a[7]*a[14]+a[4]*a[2]*a[15]-a[4]*a[3]*a[14]-a[12]*a[2]*a[7]+a[12]*a[3]*a[6];
  inv[10] = a[0]*a[5]*a[15]-a[0]*a[7]*a[13]-a[4]*a[1]*a[15]+a[4]*a[3]*a[13]+a[12]*a[1]*a[7]-a[12]*a[3]*a[5];
  inv[14] = -a[0]*a[5]*a[14]+a[0]*a[6]*a[13]+a[4]*a[1]*a[14]-a[4]*a[2]*a[13]-a[12]*a[1]*a[6]+a[12]*a[2]*a[5];
  inv[3] = -a[1]*a[6]*a[11]+a[1]*a[7]*a[10]+a[5]*a[2]*a[11]-a[5]*a[3]*a[10]-a[9]*a[2]*a[7]+a[9]*a[3]*a[6];
  inv[7] = a[0]*a[6]*a[11]-a[0]*a[7]*a[10]-a[4]*a[2]*a[11]+a[4]*a[3]*a[10]+a[8]*a[2]*a[7]-a[8]*a[3]*a[6];
  inv[11] = -a[0]*a[5]*a[11]+a[0]*a[7]*a[9]+a[4]*a[1]*a[11]-a[4]*a[3]*a[9]-a[8]*a[1]*a[7]+a[8]*a[3]*a[5];
  inv[15] = a[0]*a[5]*a[10]-a[0]*a[6]*a[9]-a[4]*a[1]*a[10]+a[4]*a[2]*a[9]+a[8]*a[1]*a[6]-a[8]*a[2]*a[5];
  const double det = a[0]*inv[0]+a[1]*inv[4]+a[2]*inv[8]+a[3]*inv[12];
  if (std::abs(det) < 1e-30)
    return false;
  for (int i = 0; i < 16; ++i) out[i] = inv[i] / det;
  return true;
}

// The camera of a view-projection (row vectors, D3D clip: w = view z), from its inverse: the centre is where clip
// (0, 0, k, 0) comes from, the depth planes' centres clip (0, 0, 0, 1) and (0, 0, 1, 1). The game's depth is
// inverted (the near plane at 1), so the nearer of the two is the near plane.
struct CameraInfo {
  float pos[3] = {}, up[3] = {0, 1, 0}, right[3] = {1, 0, 0}, forward[3] = {0, 0, 1};
  float near_z = 0.1f, far_z = 10000.0f, fov_y = 1.0f, aspect = 16.0f / 9.0f;
  bool valid = false;
};
CameraInfo g_cam;

CameraInfo CameraFromInverse(const double inv[16]) {
  auto point = [&](double x, double y, double z, double w, double out[3]) {
    double h[4];
    for (int j = 0; j < 4; ++j) h[j] = x * inv[0 * 4 + j] + y * inv[1 * 4 + j] + z * inv[2 * 4 + j] + w * inv[3 * 4 + j];
    if (std::abs(h[3]) < 1e-20)
      return false;
    for (int j = 0; j < 3; ++j) out[j] = h[j] / h[3];
    return true;
  };
  auto length = [](const double v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); };
  CameraInfo c;
  double centre[3], plane0[3], plane1[3];
  if (!point(0, 0, 1, 0, centre) || !point(0, 0, 0, 1, plane0) || !point(0, 0, 1, 1, plane1))
    return c;
  double d0 = 0.0, d1 = 0.0;
  for (int j = 0; j < 3; ++j) {
    d0 += (plane0[j] - centre[j]) * (plane0[j] - centre[j]);
    d1 += (plane1[j] - centre[j]) * (plane1[j] - centre[j]);
  }
  const double near_clip = d1 < d0 ? 1.0 : 0.0, far_clip = 1.0 - near_clip;
  double near_c[3], far_c[3], top[3], side[3];
  if (!point(0, 0, near_clip, 1, near_c) || !point(0, 0, far_clip, 1, far_c) || !point(0, 1, near_clip, 1, top) ||
      !point(1, 0, near_clip, 1, side))
    return c;
  double fwd[3], up[3], right[3], to_far[3];
  for (int j = 0; j < 3; ++j) {
    fwd[j] = near_c[j] - centre[j];
    up[j] = top[j] - near_c[j];
    right[j] = side[j] - near_c[j];
    to_far[j] = far_c[j] - centre[j];
  }
  const double n = length(fwd), f = length(to_far), u = length(up), r = length(right);
  if (n <= 0.0 || f <= n || u <= 0.0 || r <= 0.0)
    return c;
  for (int j = 0; j < 3; ++j) {
    c.pos[j] = float(centre[j]);
    c.forward[j] = float(fwd[j] / n);
    c.up[j] = float(up[j] / u);
    c.right[j] = float(right[j] / r);
  }
  c.near_z = float(n);
  c.far_z = float(f);
  c.fov_y = float(2.0 * std::atan(u / n));
  c.aspect = float(r / u);
  c.valid = true;
  return c;
}

uint32_t LoadBE32(const uint8_t *p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]);
}
uint16_t LoadBE16(const uint8_t *p) { return uint16_t(p[0] << 8 | p[1]); }

float Halton(uint32_t index, uint32_t base) {
  float f = 1.0f, r = 0.0f;
  for (uint32_t i = index; i > 0; i /= base) {
    f /= float(base);
    r += f * float(i % base);
  }
  return r;
}

void NextJitter() {
  if (g_kind == UpscalerKind::kOff || g_kind == UpscalerKind::kBilinear || g_kind == UpscalerKind::kFxaa ||
      g_kind == UpscalerKind::kSmaa) {
    g_jitter[0] = g_jitter[1] = 0.0f;
    return;
  }
  // Without something to join the frames (missing DLL, refused context) the half pixel shift would only make the image
  // shake.
  if (g_failed_frames >= 2) {
    g_jitter[0] = g_jitter[1] = 0.0f;
    return;
  }
  const uint32_t phase = uint32_t(g_frame % g_phases) + 1;  // Halton from 1 (0 is the corner)
  g_jitter[0] = Halton(phase, 2) - 0.5f;
  g_jitter[1] = Halton(phase, 3) - 0.5f;
}

UpscalerKind ParseKind(const std::string &v) {
  if (v == "bilinear") return UpscalerKind::kBilinear;
  if (v == "fsr") return UpscalerKind::kFsr;
  if (v == "fsr4") return UpscalerKind::kFsr4;
  if (v == "dlss") return UpscalerKind::kDlss;
  if (v == "xess") return UpscalerKind::kXess;
  return UpscalerKind::kOff;
}

float Ratio(const std::string &q) {
  if (q == "native") return 1.0f;
  if (q == "balanced") return 1.7f;
  if (q == "performance") return 2.0f;
  if (q == "ultra_performance") return 3.0f;
  return 1.5f;
}

} // namespace

void LatchUpscaleOptionsLocked(RenderScale output) {
  const std::string &upscaler = REXCVAR_GET(renut_upscaler);
  const std::string &quality = REXCVAR_GET(renut_upscale_quality);
  const std::string &aa = REXCVAR_GET(renut_antialiasing);
  if (g_latched && output == g_output && upscaler == g_opt_upscaler && quality == g_opt_quality && aa == g_opt_aa)
    return;
  const bool changed = g_latched;
  g_latched = true;
  g_opt_upscaler = upscaler;
  g_opt_quality = quality;
  g_opt_aa = aa;
  const UpscalerKind old_kind = g_kind;
  const RenderScale old_input = g_input;
  const uint32_t old_samples = g_samples_override;
  g_output = output;
  g_input = output;
  // renut_antialiasing=fsr/fsr4/xess/dlss with no upscaler: that upscaler at the output's own resolution (its
  // antialiasing only: FSR native AA, XeSS AA, DLAA).
  const bool aa_upscaler = upscaler == "off" && (aa == "fsr" || aa == "fsr4" || aa == "xess" || aa == "dlss");
  const std::string &eff_upscaler = aa_upscaler ? aa : upscaler;
  const std::string eff_quality = aa_upscaler ? std::string("native") : quality;
  g_kind = ParseKind(eff_upscaler);
  g_samples_override = 0;
  if (g_kind == UpscalerKind::kOff) {
    if (aa == "fxaa") g_kind = UpscalerKind::kFxaa;
    else if (aa == "smaa" && SmaaAvailable()) g_kind = UpscalerKind::kSmaa;
    else if (aa == "off") g_samples_override = 1;
    else if (aa == "msaa2") g_samples_override = 2;
    else if (aa == "msaa8") g_samples_override = 8;
  }
  // A new mode: the targets of the view are made again at the next bind (their keys change with it); the history of
  // the temporal upscaler and the depth target noted for it are of the old ones.
  if (changed && (g_kind != old_kind || !(g_input == old_input) || g_samples_override != old_samples ||
                  ParseKind(eff_upscaler) != UpscalerKind::kOff)) {
    BumpSurfaceEpochLocked();
    g_reset_history = true;
    g_failed_frames = 0;
    g_written_va = 0;
    g_main_depth = nullptr;
  }
  if (g_kind == UpscalerKind::kOff || g_kind == UpscalerKind::kFxaa || g_kind == UpscalerKind::kSmaa) {
    NextJitter();
    RGPU_INFO("NBA antialiasing: {} (main view {}, {:.3f}x)", aa,
              g_kind == UpscalerKind::kFxaa   ? "1 sample, FXAA at its resolve"
              : g_kind == UpscalerKind::kSmaa ? "1 sample, SMAA at its resolve"
              : g_samples_override         ? "samples as chosen"
                                           : "the game's samples",
              g_output.Factor());
    return;
  }
  // The scale at or below output / ratio closest to it.
  const float want = output.Factor() / Ratio(eff_quality);
  float best = -1.0f;
  for (uint32_t c = 0; c < RenderScale::kCount; ++c) {
    const RenderScale r{c, output.aspect};
    const float f = r.Factor();
    if (f <= output.Factor() + 1e-4f && f <= want + 1e-3f && f > best) {
      best = f;
      g_input = r;
    }
  }
  if (best < 0.0f) {
    for (uint32_t c = 0; c < RenderScale::kCount; ++c)  // nothing that low: the lowest
      if (RenderScale{c}.Factor() < g_input.Factor()) g_input = RenderScale{c, output.aspect};
  }
  {
    const float ratio = output.Factor() / g_input.Factor();
    g_phases = std::max(8u, uint32_t(std::ceil(8.0f * ratio * ratio)));
  }
  NextJitter();
  RGPU_INFO("NBA upscale: {} ({}), main view at {:.3f}x, output {:.3f}x ({}x{} from {}x{})",
            eff_upscaler, eff_quality, g_input.Factor(), g_output.Factor(),
            g_output.SizeX(1280), g_output.Size(720), g_input.SizeX(1280), g_input.Size(720));
}

UpscalerKind ActiveUpscaler() { return g_kind; }

PostAa UpscalePostAa() {
  const bool temporal = g_kind == UpscalerKind::kFsr || g_kind == UpscalerKind::kFsr4 ||
                        g_kind == UpscalerKind::kDlss || g_kind == UpscalerKind::kXess;
  if (!temporal)
    return PostAa::kOff;
  const std::string &post = REXCVAR_GET(renut_upscale_aa);
  if (post == "fxaa" && State().upscaled_compose_fxaa_ps)
    return PostAa::kFxaa;
  if (post == "smaa" && SmaaAvailable())
    return PostAa::kSmaa;
  return PostAa::kOff;
}

uint32_t MainViewSamplesOverride() { return g_kind == UpscalerKind::kOff ? g_samples_override : 0; }

uint64_t MainViewKeyBits(const d3d::SurfaceDesc &desc) {
  if (((uint32_t(desc.SurfaceInfo) >> 16) & 3) == 0)
    return 0;  // not the main view
  return uint64_t(IsUpscaledView(desc)) << 63 | uint64_t(MainViewSamplesOverride() & 15) << 59;
}

RenderScale UpscaleInputScale() { return g_input; }
RenderScale UpscaleOutputScale() { return g_output; }

UpscalerKind UpscalerRanLastFrame() {
  const bool temporal = g_kind == UpscalerKind::kFsr || g_kind == UpscalerKind::kFsr4 ||
                        g_kind == UpscalerKind::kDlss || g_kind == UpscalerKind::kXess;
  return temporal && g_ran != UpscalerKind::kOff ? g_ran : g_kind;
}

bool IsUpscaledView(const d3d::SurfaceDesc &desc) {
  if (g_kind == UpscalerKind::kOff)
    return false;
  // NBA Street: the only multisampled target, the 1280x720 3D view (and its depth). It is drawn in tiles: the
  // surface's header has one tile's size (640x384), the host target the whole screen.
  const uint32_t samples = (uint32_t(desc.SurfaceInfo) >> 16) & 3;
  return samples != 0;
}

namespace {

// Diagnostic (DESANVK_NAN_SCAN=n): every n frames, reads back from the GPU what goes into and comes out of the upscaler
// and logs how many non-finite values each image has and its black part. The result is read 8 frames after the copy.
struct NanScan {
  struct Image {
    const char *name;
    std::unique_ptr<plume::RenderBuffer> buffer;
    uint32_t w = 0, h = 0, row = 0, texel = 0, channels = 0;
    bool half = false;
  };
  Image images[3] = {{"input colour"}, {"vectors"}, {"output"}};
  uint32_t copied_at = 0;
  bool pending = false;
};

void NanScanCopyLocked(NanScan &scan, int index, plume::RenderTexture *texture, plume::RenderFormat format, uint32_t w,
                       uint32_t h, plume::RenderTextureLayout after) {
  auto &s = State();
  NanScan::Image &im = scan.images[index];
  const uint32_t texel = format == plume::RenderFormat::R16G16B16A16_FLOAT ? 8 : 4;
  const uint32_t row = (w + 63) & ~63u;
  if (!im.buffer || im.w != w || im.h != h || im.texel != texel)
    im.buffer = s.device->createBuffer(plume::RenderBufferDesc::ReadbackBuffer(uint64_t(row) * h * texel));
  im.w = w;
  im.h = h;
  im.row = row;
  im.texel = texel;
  im.half = format == plume::RenderFormat::R16G16B16A16_FLOAT || format == plume::RenderFormat::R16G16_FLOAT;
  if (!im.buffer)
    return;
  plume::RenderCommandList *cmd = s.command_list;
  cmd->barriers(plume::RenderBarrierStage::COPY,
                plume::RenderTextureBarrier(texture, plume::RenderTextureLayout::COPY_SOURCE));
  const plume::RenderBox box(0, 0, int32_t(w), int32_t(h));
  cmd->copyTextureRegion(plume::RenderTextureCopyLocation::PlacedFootprint(im.buffer.get(), format, w, h, 1, row),
                         plume::RenderTextureCopyLocation::Subresource(texture), 0, 0, 0, &box);
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS_AND_COMPUTE, plume::RenderTextureBarrier(texture, after));
}

void NanScanReport(NanScan &scan, bool only_bad = false) {
  for (NanScan::Image &im : scan.images) {
    if (!im.buffer)
      continue;
    const auto *data = static_cast<const uint8_t *>(im.buffer->map());
    if (!data)
      continue;
    uint64_t bad = 0, black = 0;
    uint32_t x0 = UINT32_MAX, y0 = UINT32_MAX, x1 = 0, y1 = 0, sample = 0;
    for (uint32_t y = 0; y < im.h; ++y) {
      for (uint32_t x = 0; x < im.w; ++x) {
        const uint8_t *p = data + (size_t(y) * im.row + x) * im.texel;
        uint32_t lo;
        std::memcpy(&lo, p, 4);
        uint16_t b16 = 0;
        if (im.texel == 8)
          std::memcpy(&b16, p + 4, 2);
        if (im.half) {
          const bool nonfinite = (lo & 0x7C00u) == 0x7C00u || (lo & 0x7C000000u) == 0x7C000000u ||
                                 (b16 & 0x7C00u) == 0x7C00u;
          if (nonfinite) {
            if (!bad++)
              sample = lo;
            x0 = std::min(x0, x);
            y0 = std::min(y0, y);
            x1 = std::max(x1, x);
            y1 = std::max(y1, y);
          }
        }
        black += im.texel == 8 ? (lo & 0x7FFF7FFFu) == 0 && (b16 & 0x7FFF) == 0 : (lo & 0x00FFFFFFu) == 0;
      }
    }
    im.buffer->unmap();
    if (bad)
      RGPU_INFO("[nan] frame {}: {} {}x{}: {} non-finite pixels in ({},{})-({},{}), first {:08X}; black {:.1f}%",
                scan.copied_at, im.name, im.w, im.h, bad, x0, y0, x1, y1, sample, 100.0 * black / (im.w * im.h));
    else if (!only_bad)
      RGPU_INFO("[nan] frame {}: {} {}x{}: ok; zero {:.1f}%", scan.copied_at, im.name, im.w, im.h,
                100.0 * black / (double(im.w) * im.h));
  }
}

// The temporal upscaler (FSR 3.1, XeSS, DLSS; FSR when the one asked for is unavailable) into dest: the upscale into an RGBA16F storage texture of dest's host size, then that colour with the
// scene's alpha into dest (DrawUpscaledComposeLocked).
bool TemporalIntoLocked(HostSurface *surface, HostTexture *dest, const MotionTextures &motion, bool reset) {
  auto &s = State();
  const uint32_t guest_w = std::min(surface->width, dest->width), guest_h = std::min(surface->height, dest->height);
  const uint32_t out_w = dest->scale.SizeX(guest_w), out_h = dest->scale.Size(guest_h);
  struct Output {
    std::unique_ptr<plume::RenderTexture> texture;
    std::unique_ptr<plume::RenderTextureView> view;
    uint32_t slot = kInvalidDescriptor, w = 0, h = 0;
  };
  static Output &out = *new Output;  // never destroyed: after the device, at exit
  if (!out.texture || out.w != out_w || out.h != out_h) {
    Video::RetireLocked(std::move(out.view));
    Video::RetireLocked(std::move(out.texture));
    plume::RenderTextureDesc desc =
        plume::RenderTextureDesc::Texture2D(out_w, out_h, 1, plume::RenderFormat::R16G16B16A16_FLOAT);
    desc.flags |= plume::RenderTextureFlag::STORAGE | plume::RenderTextureFlag::UNORDERED_ACCESS;
    out.texture = s.device->createTexture(desc);
    if (!out.texture)
      return false;
    out.texture->setName("NBA upscale output");
    out.view = out.texture->createTextureView(
        plume::RenderTextureViewDesc::Texture2D(plume::RenderFormat::R16G16B16A16_FLOAT));
    if (out.slot == kInvalidDescriptor)
      out.slot = Video::AllocateTextureSlotLocked();
    if (!out.view || out.slot == kInvalidDescriptor)
      return false;
    Video::SetTextureSlotLocked(out.slot, out.texture.get(), out.view.get());
    out.w = out_w;
    out.h = out_h;
  }
  static auto last = std::chrono::steady_clock::now();
  const auto now = std::chrono::steady_clock::now();
  UpscaleFrame f;
  f.color = surface->texture.get();
  f.color_width = surface->scale.SizeX(surface->width);
  f.color_height = surface->scale.Size(surface->height);
  f.depth = motion.depth;
  f.motion = motion.motion;
  f.output = out.texture.get();
  f.render_width = surface->scale.SizeX(guest_w);
  f.render_height = surface->scale.Size(guest_h);
  f.output_width = out_w;
  f.output_height = out_h;
  f.jitter_x = g_jitter[0];
  f.jitter_y = g_jitter[1];
  f.frame_ms = std::clamp(std::chrono::duration<float, std::milli>(now - last).count(), 1.0f, 100.0f);
  last = now;
  f.sharpness = std::clamp(float(REXCVAR_GET(renut_upscale_sharpness)), 0.0f, 1.0f);
  f.reset = reset;
  f.fsr4 = g_kind == UpscalerKind::kFsr4;
  if (g_cam.valid) {
    f.camera_near = g_cam.near_z;
    f.camera_far = g_cam.far_z;
    f.fov_y = g_cam.fov_y;
  }
  plume::RenderCommandList *cmd = s.command_list;
  TransitionSurfaceLocked(surface, plume::RenderTextureLayout::SHADER_READ);
  cmd->barriers(plume::RenderBarrierStage::COMPUTE,
                plume::RenderTextureBarrier(out.texture.get(), plume::RenderTextureLayout::GENERAL));
  static const uint32_t kUpscalerLabel = gpu_profile::Label("upscaler");
  gpu_profile::Mark(s, kUpscalerLabel);
  bool ok = false;
  if (g_kind == UpscalerKind::kDlss)
    ok = DlssDispatchLocked(s.device.get(), cmd, f);
  else if (g_kind == UpscalerKind::kXess)
    ok = XessDispatchLocked(s.device.get(), cmd, f);
  if (ok)
    g_ran = g_kind;
  if (!ok) {
    ok = FsrDispatchLocked(s.device.get(), cmd, f);
    g_ran = g_kind == UpscalerKind::kFsr4 ? UpscalerKind::kFsr4 : UpscalerKind::kFsr;
  }
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(out.texture.get(), plume::RenderTextureLayout::SHADER_READ));
  static const uint32_t scan_every = std::getenv("DESANVK_NAN_SCAN") ? uint32_t(std::atoi(std::getenv("DESANVK_NAN_SCAN"))) : 0;
  if (scan_every) {
    static NanScan &scan = *new NanScan;
    // The vectors in every frame (read 4 frames later): the instant an invalid one appears.
    static NanScan *every = new NanScan[4];
    NanScan &one = every[uint32_t(g_frame) & 3];
    if (one.pending)
      NanScanReport(one, true);
    NanScanCopyLocked(one, 1, f.motion, plume::RenderFormat::R16G16_FLOAT, f.render_width, f.render_height,
                      plume::RenderTextureLayout::SHADER_READ);
    one.copied_at = uint32_t(g_frame);
    one.pending = true;
    if (scan.pending && uint32_t(g_frame) - scan.copied_at >= 8) {
      NanScanReport(scan);
      scan.pending = false;
    }
    if (!scan.pending && uint32_t(g_frame) - scan.copied_at >= scan_every) {
      static bool logged = false;
      if (!logged)
        RGPU_INFO("[nan] input colour format {}", int(surface->format));
      logged = true;
      NanScanCopyLocked(scan, 0, f.color, surface->format, f.render_width, f.render_height,
                        plume::RenderTextureLayout::SHADER_READ);
      NanScanCopyLocked(scan, 1, f.motion, plume::RenderFormat::R16G16_FLOAT, f.render_width, f.render_height,
                        plume::RenderTextureLayout::SHADER_READ);
      NanScanCopyLocked(scan, 2, f.output, plume::RenderFormat::R16G16B16A16_FLOAT, out_w, out_h,
                        plume::RenderTextureLayout::SHADER_READ);
      scan.copied_at = uint32_t(g_frame);
      scan.pending = true;
    }
  }
  static const uint32_t kComposeLabel = gpu_profile::Label("upscaler: compose and SMAA/FXAA");
  gpu_profile::Mark(s, kComposeLabel);
  return ok && DrawUpscaledComposeLocked(surface, out.slot, dest, UpscalePostAa(), out.texture.get(), out.view.get());
}

} // namespace

bool UpscaleResolveLocked(HostSurface *surface, uint32_t dest_va, const d3d::TextureFetchConstant *dest_format) {
  if (g_kind == UpscalerKind::kOff || !surface || surface->depth || !surface->texture || !(surface->scale == g_input) ||
      (g_input == g_output && g_kind == UpscalerKind::kBilinear) || !surface->upscaled)
    return false;
  if (g_written_va == dest_va && g_written_frame == g_frame)
    return true;  // the whole view is in it already (the other tiles)
  HostTexture *dest = GetResolveTextureLocked(dest_va, surface->format, g_output, dest_format);
  if (!dest || !dest->texture || !dest->render_target)
    return false;
  if (g_kind == UpscalerKind::kFxaa || g_kind == UpscalerKind::kSmaa) {
    const bool drawn = g_kind == UpscalerKind::kSmaa ? DrawSmaaResolveLocked(surface, dest)
                                                     : DrawFxaaResolveLocked(surface, dest);
    if (!drawn && !DrawScaledResolveLocked(surface, dest))
      return false;
    g_written_va = dest_va;
    g_written_frame = g_frame;
    return true;
  }

  // The motion vectors and depth (the temporal upscalers): R = inverse(current) x previous (rows); with no camera
  // yet (or a singular one) R is the identity and the history is dropped.
  // A check: |MV| x 40 in the scene. DESANVK_MV_SHOW=2: the camera's and the players' (what the upscaler gets).
  static const char *show_env = std::getenv("DESANVK_MV_SHOW");
  static const bool show_all = show_env && show_env[0] == '2';
  static const bool show = show_env != nullptr && !show_all;
  const bool temporal = g_kind == UpscalerKind::kFsr || g_kind == UpscalerKind::kFsr4 || g_kind == UpscalerKind::kDlss ||
                        g_kind == UpscalerKind::kXess;
  bool reset = true;
  MotionTextures motion;
  if (g_main_depth && (temporal || show)) {
    float r[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float current[16], previous[16];
    double inv[16];
    double inv_r[16];
    bool have_r = false;
    if (UpscaleCamera(current, previous) && Inverse(current, inv)) {
      g_cam = CameraFromInverse(inv);
      static uint32_t logged = 0;
      if (g_cam.valid && logged++ % 600 == 0)
        RGPU_INFO("NBA camera: near {:.3f}, far {:.1f}, fov {:.1f} deg, aspect {:.3f}, pos {:.1f} {:.1f} {:.1f}",
                  g_cam.near_z, g_cam.far_z, g_cam.fov_y * 57.29578f, g_cam.aspect, g_cam.pos[0], g_cam.pos[1],
                  g_cam.pos[2]);
      for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
          double v = 0.0;
          for (int k = 0; k < 4; ++k) v += inv[i * 4 + k] * double(previous[k * 4 + j]);
          r[i * 4 + j] = float(v);
        }
      reset = false;
      have_r = Inverse(r, inv_r);
    }
    // R works on clip z/w; the depth image holds the viewport's mapping of it, d = min + (max - min) z/w. D takes
    // (x, y, d, 1) to (x, y, z/w, 1): the vectors' shader reprojects with D R; the frame generation gets R in the
    // stored depth's space, D R D^-1 (and back, D R^-1 D^-1).
    const float range = g_depth_range[1] - g_depth_range[0];
    float r_stored[16], r_mv[16];
    std::memcpy(r_mv, r, sizeof(r));
    std::memcpy(r_stored, r, sizeof(r));
    float inv_r_stored[16];
    for (int i = 0; i < 16; ++i) inv_r_stored[i] = have_r ? float(inv_r[i]) : r[i];
    if (std::fabs(range) > 1e-6f) {
      const double a = 1.0 / range, b = -double(g_depth_range[0]) / range;
      const double dm[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, a, 0, 0, 0, b, 1};
      const double dinv[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, range, 0, 0, 0, g_depth_range[0], 1};
      auto mul = [](const double x[16], const double y[16], double out[16]) {
        for (int i = 0; i < 4; ++i)
          for (int j = 0; j < 4; ++j) {
            double v = 0.0;
            for (int k = 0; k < 4; ++k) v += x[i * 4 + k] * y[k * 4 + j];
            out[i * 4 + j] = v;
          }
      };
      double rd[16], ird[16], t[16], u[16];
      for (int i = 0; i < 16; ++i) {
        rd[i] = r[i];
        ird[i] = have_r ? inv_r[i] : r[i];
      }
      mul(dm, rd, t);  // D R
      for (int i = 0; i < 16; ++i) r_mv[i] = float(t[i]);
      mul(t, dinv, u);  // D R D^-1
      for (int i = 0; i < 16; ++i) r_stored[i] = float(u[i]);
      mul(dm, ird, t);
      mul(t, dinv, u);  // D R^-1 D^-1
      for (int i = 0; i < 16; ++i) inv_r_stored[i] = float(u[i]);
    }
    static bool range_logged = false;
    if (!range_logged && !reset) {
      range_logged = true;
      RGPU_INFO("NBA main view: depth range {} to {}", g_depth_range[0], g_depth_range[1]);
    }
    if (show) {
      DrawMotionVectorsLocked(g_main_depth, r_mv, dest);
      g_written_va = dest_va;
      g_written_frame = g_frame;
      return true;
    }
    static const uint32_t kMotionLabel = gpu_profile::Label("motion vectors");
    gpu_profile::Mark(State(), kMotionLabel);
    g_motion_slot = DrawMotionVectorsLocked(g_main_depth, r_mv, nullptr, &motion);
    g_motion_frame = g_frame;
    // The players over the camera: their movement (bones and displacement), which the depth does not give.
    static const bool object_motion = std::getenv("DESANVK_MV_OBJECTS") == nullptr || std::getenv("DESANVK_MV_OBJECTS")[0] != '0';
    if (motion.motion && !reset && object_motion) {
      const uint32_t drawn = DrawObjectMotionLocked(g_main_depth, motion);
      static uint32_t logged = 0;
      if (logged++ % 600 == 0)
        RGPU_INFO("NBA motion: {} draws with their own vectors ({} cloth)", drawn, ClothMotionDrawnLocked());
    } else {
      ResetObjectMotionLocked();
    }
    if (show_all && g_motion_slot != kInvalidDescriptor) {
      HostTexture *dest = GetResolveTextureLocked(dest_va, surface->format, g_output, dest_format);
      if (dest && DrawMotionShowLocked(g_motion_slot, dest)) {
        g_written_va = dest_va;
        g_written_frame = g_frame;
        return true;
      }
    }
    if (motion.motion && motion.depth && FrameGenEnabled()) {
      FrameGenFrame fg;
      const uint32_t guest_w = std::min(surface->width, dest->width), guest_h = std::min(surface->height, dest->height);
      fg.depth = motion.depth;
      fg.motion = motion.motion;
      fg.render_width = surface->scale.SizeX(guest_w);
      fg.render_height = surface->scale.Size(guest_h);
      fg.jitter_x = g_jitter[0];
      fg.jitter_y = g_jitter[1];
      fg.reset = reset;
      fg.object_draws = ObjectMotionSoughtLocked();
      std::memcpy(fg.clip_to_prev, r_stored, sizeof(r_stored));
      std::memcpy(fg.prev_to_clip, inv_r_stored, sizeof(inv_r_stored));
      if (g_cam.valid) {
        std::memcpy(fg.camera_pos, g_cam.pos, sizeof(fg.camera_pos));
        std::memcpy(fg.camera_up, g_cam.up, sizeof(fg.camera_up));
        std::memcpy(fg.camera_right, g_cam.right, sizeof(fg.camera_right));
        std::memcpy(fg.camera_forward, g_cam.forward, sizeof(fg.camera_forward));
        fg.camera_near = g_cam.near_z;
        fg.camera_far = g_cam.far_z;
        fg.fov_y = g_cam.fov_y;
        fg.aspect = g_cam.aspect;
      }
      FrameGenNoteInputsLocked(fg);
    }
  }

  bool ok = false;
  if (temporal && motion.motion) {
    ok = TemporalIntoLocked(surface, dest, motion, reset || g_reset_history);
    if (ok) {
      g_reset_history = false;
      g_failed_frames = 0;
    } else if (g_failed_frames < 2) {
      ++g_failed_frames;
    }
  }
  if (!ok)
    ok = DrawScaledResolveLocked(surface, dest);
  if (!ok)
    return false;
  g_written_va = dest_va;
  g_written_frame = g_frame;
  return true;
}

void UpscaleFrameEndLocked() {
  ++g_frame;
  NextJitter();
  // The frame's camera: the one most main-view draws used.
  const CameraVote *best = nullptr;
  for (uint32_t i = 0; i < g_vote_count; ++i)
    if (!best || g_votes[i].draws > best->draws)
      best = &g_votes[i];
  std::memcpy(g_camera[1], g_camera[0], sizeof(g_camera[0]));
  g_camera_valid[1] = g_camera_valid[0];
  g_camera_valid[0] = best != nullptr;
  if (best)
    std::memcpy(g_camera[0], best->rows, sizeof(g_camera[0]));
  g_vote_count = 0;
}

void NoteShaderConstantTable(uint64_t hash, const uint8_t *container, uint32_t container_size) {
  // d3d::ShaderContainer: +0x10 the constant table's offset; there a size word, then D3DXSHADER_CONSTANTTABLE (size,
  // creator, version, constants, constantInfo, flags, target), whose offsets are from its start; each
  // D3DXSHADER_CONSTANTINFO is 20 bytes: name, register set (2 = float4), register index, count, reserved, type info,
  // default value. All big-endian.
  int reg = -1, ball = -1;
  if (container && container_size >= 0x24) {
    const uint32_t ct_offset = LoadBE32(container + 0x10);
    if (ct_offset && ct_offset + 4 + 28 <= container_size) {
      const uint8_t *table = container + ct_offset + 4;
      const uint32_t table_size = container_size - ct_offset - 4;
      const uint32_t count = LoadBE32(table + 12), infos = LoadBE32(table + 16);
      for (uint32_t i = 0; i < count && infos + (i + 1) * 20 <= table_size; ++i) {
        const uint8_t *info = table + infos + i * 20;
        const uint32_t name = LoadBE32(info);
        if (name >= table_size || LoadBE16(info + 4) != 2 || LoadBE16(info + 8) < 4)
          continue;
        const char *s = reinterpret_cast<const char *>(table + name);
        const std::string_view n(s, strnlen(s, table_size - name));
        if (n == "kViewProjMatrix")
          reg = LoadBE16(info + 6);
        else if (n == "kBallMatrix")
          ball = LoadBE16(info + 6);
      }
    }
  }
  std::lock_guard lock(g_viewproj_mutex);
  g_viewproj_register[hash] = reg;
  g_ball_register[hash] = ball;
}

int BallMatrixRegister(uint64_t hash) {
  std::lock_guard lock(g_viewproj_mutex);
  auto it = g_ball_register.find(hash);
  return it != g_ball_register.end() ? it->second : -1;
}

int ViewProjRegister(uint64_t hash) {
  std::lock_guard lock(g_viewproj_mutex);
  auto it = g_viewproj_register.find(hash);
  return it != g_viewproj_register.end() ? it->second : -1;
}

void NoteViewProjLocked(const float rows[16]) {
  for (uint32_t i = 0; i < g_vote_count; ++i) {
    if (std::memcmp(g_votes[i].rows, rows, sizeof(g_votes[i].rows)) == 0) {
      ++g_votes[i].draws;
      return;
    }
  }
  if (g_vote_count < std::size(g_votes)) {
    std::memcpy(g_votes[g_vote_count].rows, rows, sizeof(g_votes[0].rows));
    g_votes[g_vote_count++].draws = 1;
  }
}

bool UpscaleCamera(float current[16], float previous[16]) {
  const CameraVote *best = nullptr;
  for (uint32_t i = 0; i < g_vote_count; ++i)
    if (!best || g_votes[i].draws > best->draws)
      best = &g_votes[i];
  if (!best || !g_camera_valid[0])
    return false;
  std::memcpy(current, best->rows, sizeof(best->rows));
  std::memcpy(previous, g_camera[0], sizeof(g_camera[0]));
  return true;
}

void NoteMainDepthLocked(HostSurface *depth, float min_z, float max_z) {
  if (depth) {
    g_main_depth = depth;
    g_depth_range[0] = min_z;
    g_depth_range[1] = max_z;
  }
}

void ForgetMainDepthLocked(const HostSurface *surface) {
  if (g_main_depth == surface)
    g_main_depth = nullptr;
}

uint32_t UpscaleMotionSlot() { return g_motion_frame == g_frame ? g_motion_slot : ~0u; }

float UpscaleJitterX() { return g_jitter[0]; }
float UpscaleJitterY() { return g_jitter[1]; }
uint32_t UpscaleFrameIndex() { return uint32_t(g_frame); }
bool UpscaleWantsObjectMotion() {
  return g_kind == UpscalerKind::kFsr || g_kind == UpscalerKind::kFsr4 || g_kind == UpscalerKind::kDlss ||
         g_kind == UpscalerKind::kXess;
}

} // namespace renut::gpu
