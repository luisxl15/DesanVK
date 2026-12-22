/**
 * @file    gpu/render/frame_gen.cpp
 * @brief   NBA: see frame_gen.h.
 */
#include "renut_engine/gpu/render/frame_gen.h"

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>
#include <string>
#include <thread>

#include <plume_render_interface.h>
#include <rex/cvar.h>

#include "renut_engine/gpu/backend/gpu_profile.h"
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/backend/video_internal.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/upscale.h"

REXCVAR_DEFINE_STRING(renut_frame_generation, "off", "Nuts&Bolts/Graphics",
                      "NBA: frame generation, one frame between each two of the game's: off, fsr (AMD FSR 3.1), dlss "
                      "(NVIDIA DLSS-G, RTX 40 and later; FSR elsewhere). Needs a temporal renut_upscaler");

namespace renut::gpu {

namespace {

using Clock = std::chrono::steady_clock;

enum class Kind { kOff, kFsr, kDlss };

Kind CurrentKind() {
  const std::string v = REXCVAR_GET(renut_frame_generation);
  if (v == "fsr") return Kind::kFsr;
  if (v == "dlss") return Kind::kDlss;
  return Kind::kOff;
}

FrameGenFrame g_inputs;
bool g_have_inputs = false;     // noted since the last present
bool g_had_inputs = false;      // the last present had them (else the next generation resets)
uint64_t g_frame_id = 0;
Clock::time_point g_last_present{};
float g_interval_ms = 16.7f;     // the game's present interval, smoothed
Clock::time_point g_generated_at{};
bool g_pace = false;
uint32_t g_fg_slot = ~0u;
uint32_t g_generated = 0, g_presents = 0;  // in the current 10 s
std::atomic<uint64_t> g_generated_total{0};  // NBA (performance monitor): FrameGenGeneratedTotal
Clock::time_point g_report_at{};
uint32_t g_last_resolved_va = 0;  // the surface of the last colour resolve
uint32_t g_final_va = 0;          // the one resolved last before the last present
bool g_hudless_taken = false;     // this frame's copy before the HUD was made

struct Output {
  std::unique_ptr<plume::RenderTexture> texture;
  std::unique_ptr<plume::RenderTextureView> view;
  plume::RenderTextureLayout layout = plume::RenderTextureLayout::UNKNOWN;
  uint32_t slot = kInvalidDescriptor, w = 0, h = 0, format = 0;
};

Output &TheOutput() {
  static Output &out = *new Output;  // never destroyed: after the device, at exit
  return out;
}

struct Hudless {
  std::unique_ptr<plume::RenderTexture> texture;
  uint32_t slot = kInvalidDescriptor;
  uint32_t w = 0, h = 0, format = 0;
};

Hudless &TheHudless() {
  static Hudless &h = *new Hudless;
  return h;
}

// The vectors and the depth at the size the generation works at, when the view is drawn larger than it. False: they
// could not be reduced, and the generation cannot run with a view larger than the frame.
struct ReducedInputs {
  std::unique_ptr<plume::RenderTexture> motion, depth;
  std::unique_ptr<plume::RenderFramebuffer> framebuffer;
  std::unique_ptr<plume::RenderPipeline> pipeline;
  const plume::RenderTexture *source_motion = nullptr, *source_depth = nullptr;
  uint32_t source_w = 0, source_h = 0;
  uint32_t motion_slot = kInvalidDescriptor, depth_slot = kInvalidDescriptor;
  uint32_t w = 0, h = 0;
};

ReducedInputs &TheReducedInputs() {
  static ReducedInputs &r = *new ReducedInputs;  // never destroyed: after the device, at exit
  return r;
}

// False: they could not be reduced, and the generation cannot run with a view larger than the frame.
bool ReduceInputsLocked(FrameGenFrame &f) {
  if (f.render_width <= f.width && f.render_height <= f.height)
    return true;
  auto &s = State();
  ReducedInputs &r = TheReducedInputs();
  if (!s.motion_reduce_ps || !s.present_vs || !s.utility_layout)
    return false;
  if (!r.framebuffer || r.w != f.width || r.h != f.height) {
    Video::RetireLocked(std::move(r.framebuffer));
    Video::RetireLocked(std::move(r.motion));
    Video::RetireLocked(std::move(r.depth));
    plume::RenderTextureDesc desc =
        plume::RenderTextureDesc::Texture2D(f.width, f.height, 1, plume::RenderFormat::R16G16_FLOAT);
    desc.flags |= plume::RenderTextureFlag::RENDER_TARGET;
    r.motion = s.device->createTexture(desc);
    desc.format = plume::RenderFormat::R32_FLOAT;
    r.depth = s.device->createTexture(desc);
    if (!r.motion || !r.depth)
      return false;
    r.motion->setName("NBA frame generation vectors");
    r.depth->setName("NBA frame generation depth");
    const plume::RenderTexture *targets[] = {r.motion.get(), r.depth.get()};
    r.framebuffer = s.device->createFramebuffer(plume::RenderFramebufferDesc(targets, 2));
    if (!r.framebuffer)
      return false;
    r.w = f.width;
    r.h = f.height;
    RGPU_INFO("Frame generation: vectors and depth {}x{} reduced to {}x{}", f.render_width, f.render_height, r.w, r.h);
  }
  if (!r.pipeline) {
    plume::RenderGraphicsPipelineDesc desc;
    desc.pipelineLayout = s.utility_layout.get();
    desc.vertexShader = s.present_vs.get();
    desc.pixelShader = s.motion_reduce_ps.get();
    desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
    desc.cullMode = plume::RenderCullMode::NONE;
    desc.renderTargetCount = 2;
    desc.renderTargetFormat[0] = plume::RenderFormat::R16G16_FLOAT;
    desc.renderTargetFormat[1] = plume::RenderFormat::R32_FLOAT;
    desc.renderTargetBlend[0] = desc.renderTargetBlend[1] = plume::RenderBlendDesc::Copy();
    desc.depthTargetFormat = plume::RenderFormat::UNKNOWN;
    r.pipeline = s.device->createGraphicsPipeline(desc);
    if (!r.pipeline)
      return false;
  }
  if (r.source_motion != f.motion || r.source_depth != f.depth || r.source_w != f.render_width ||
      r.source_h != f.render_height) {
    // New slots: the old ones may be in use by a frame on the GPU.
    if (r.motion_slot != kInvalidDescriptor)
      Video::FreeTextureSlotLocked(r.motion_slot);
    if (r.depth_slot != kInvalidDescriptor)
      Video::FreeTextureSlotLocked(r.depth_slot);
    r.motion_slot = Video::AllocateTextureSlotLocked();
    r.depth_slot = Video::AllocateTextureSlotLocked();
    r.source_motion = nullptr;
    if (r.motion_slot == kInvalidDescriptor || r.depth_slot == kInvalidDescriptor)
      return false;
    Video::SetTextureSlotLocked(r.motion_slot, f.motion, nullptr);
    Video::SetTextureSlotLocked(r.depth_slot, f.depth, nullptr);
    r.source_motion = f.motion;
    r.source_depth = f.depth;
    r.source_w = f.render_width;
    r.source_h = f.render_height;
  }
  plume::RenderCommandList *cmd = s.command_list;
  const plume::RenderTextureBarrier write[] = {
      plume::RenderTextureBarrier(r.motion.get(), plume::RenderTextureLayout::COLOR_WRITE),
      plume::RenderTextureBarrier(r.depth.get(), plume::RenderTextureLayout::COLOR_WRITE)};
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS, write, 2);
  cmd->setFramebuffer(r.framebuffer.get());
  cmd->setViewports(plume::RenderViewport(0.0f, 0.0f, float(r.w), float(r.h)));
  cmd->setScissors(plume::RenderRect(0, 0, int32_t(r.w), int32_t(r.h)));
  cmd->setGraphicsPipelineLayout(s.utility_layout.get());
  cmd->setPipeline(r.pipeline.get());
  cmd->setGraphicsDescriptorSet(s.texture_set.get(), 0);
  cmd->setGraphicsDescriptorSet(s.sampler_set.get(), 1);
  UtilityPush push{};
  push.scale[0] = float(f.render_width) / float(r.w);
  push.scale[1] = float(f.render_height) / float(r.h);
  push.texture_index = r.motion_slot;
  std::memcpy(&push.param0, &r.depth_slot, sizeof(uint32_t));
  cmd->setGraphicsPushConstants(0, &push, 0, sizeof(push));
  cmd->drawInstanced(3, 1, 0, 0);
  cmd->setFramebuffer(nullptr);
  const plume::RenderTextureBarrier read[] = {
      plume::RenderTextureBarrier(r.motion.get(), plume::RenderTextureLayout::SHADER_READ),
      plume::RenderTextureBarrier(r.depth.get(), plume::RenderTextureLayout::SHADER_READ)};
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS_AND_COMPUTE, read, 2);
  f.motion = r.motion.get();
  f.depth = r.depth.get();
  f.jitter_x *= float(r.w) / float(f.render_width);  // in pixels of the view
  f.jitter_y *= float(r.h) / float(f.render_height);
  f.render_width = r.w;
  f.render_height = r.h;
  return true;
}

// Measurement (DESANVK_FG_DUMP=folder): three consecutive frames, with what the generation received and returned, in raw
// files, from generated frame DESANVK_FG_DUMP_AT on; with DESANVK_FG_DUMP_PAIRS=1, the three ending in one where the number of
// players in view changed.
struct FrameGenDump {
  struct Image {
    std::unique_ptr<plume::RenderBuffer> buffer;
    std::string name;
    uint32_t row = 0, h = 0, texel = 0;
  };
  Image images[3][5];  // a ring of frames
  uint32_t frames = 0, last = 0, draws = 0;
  uint64_t last_id = 0;
  bool taken = false, done = false;
};

void DumpLocked(const FrameGenFrame &f) {
  static const char *dir = std::getenv("DESANVK_FG_DUMP");
  if (!dir)
    return;
  static const uint64_t from = [] {
    const char *at = std::getenv("DESANVK_FG_DUMP_AT");
    return at ? std::strtoull(at, nullptr, 10) : 200ull;
  }();
  static const bool on_change = std::getenv("DESANVK_FG_DUMP_PAIRS") != nullptr;
  static FrameGenDump &d = *new FrameGenDump;
  if (d.done || f.frame_id < from)
    return;
  auto &s = State();
  if (!d.taken) {
    const uint32_t ring = d.frames % 3;
    const auto copy = [&](int index, const char *name, plume::RenderTexture *texture, plume::RenderFormat format,
                          uint32_t w, uint32_t h) {
      if (!texture)
        return;
      FrameGenDump::Image &im = d.images[ring][index];
      const uint32_t row = (w + 63) & ~63u;
      if (!im.buffer || im.row != row || im.h != h) {
        im.buffer = s.device->createBuffer(plume::RenderBufferDesc::ReadbackBuffer(uint64_t(row) * h * 4));
        im.texel = 4;
        im.row = row;
        im.h = h;
      }
      if (!im.buffer)
        return;
      im.name = name;
      s.command_list->barriers(plume::RenderBarrierStage::COPY,
                               plume::RenderTextureBarrier(texture, plume::RenderTextureLayout::COPY_SOURCE));
      const plume::RenderBox box(0, 0, int32_t(w), int32_t(h));
      s.command_list->copyTextureRegion(
          plume::RenderTextureCopyLocation::PlacedFootprint(im.buffer.get(), format, w, h, 1, row),
          plume::RenderTextureCopyLocation::Subresource(texture), 0, 0, 0, &box);
      s.command_list->barriers(plume::RenderBarrierStage::GRAPHICS_AND_COMPUTE,
                               plume::RenderTextureBarrier(texture, plume::RenderTextureLayout::SHADER_READ));
    };
    const auto colour = plume::RenderFormat(UpscaleTextureRenderFormat(f.present_color));
    copy(0, "final", f.present_color, colour, f.width, f.height);
    copy(1, "semhud", f.hudless, colour, f.width, f.height);
    copy(2, "motion", f.motion, plume::RenderFormat::R16G16_FLOAT, f.render_width, f.render_height);
    copy(3, "depth", f.depth, plume::RenderFormat::R32_FLOAT, f.render_width, f.render_height);
    copy(4, "gerado", f.output, colour, f.width, f.height);
    d.last = ring;
    d.last_id = f.frame_id;
    d.taken = d.frames >= 2 && (!on_change || (d.draws && f.object_draws && d.draws != f.object_draws));
    RGPU_INFO("[dump] frame {}: {} draws (before {}), jitter {} {}, near {} far {} fov {}, {} ms, reset {}", d.frames,
              f.object_draws, d.draws, f.jitter_x, f.jitter_y, f.camera_near, f.camera_far, f.fov_y, f.frame_ms, f.reset);
    d.draws = f.object_draws;
    ++d.frames;
    return;
  }
  if (f.frame_id < d.last_id + 8)
    return;
  for (uint32_t k = 0; k < 3; ++k) {
    for (FrameGenDump::Image &im : d.images[(d.last + 1 + k) % 3]) {
      const void *data = im.buffer ? im.buffer->map() : nullptr;
      if (!data)
        continue;
      const std::string name = im.name + std::to_string(k) + "_" + std::to_string(im.row) + "x" + std::to_string(im.h) +
                               (im.name == "motion" ? "_26.raw" : im.name == "depth" ? "_34.raw" : "_24.raw");
      std::ofstream(std::string(dir) + "/" + name, std::ios::binary)
          .write(static_cast<const char *>(data), std::streamsize(uint64_t(im.row) * im.h * im.texel));
      im.buffer->unmap();
      im.buffer.reset();
    }
  }
  d.done = true;
  RGPU_INFO("[dump] written to {}", dir);
}

bool EnsureOutput(uint32_t w, uint32_t h, uint32_t format) {
  auto &s = State();
  Output &out = TheOutput();
  if (out.texture && out.w == w && out.h == h && out.format == format)
    return true;
  Video::RetireLocked(std::move(out.view));
  Video::RetireLocked(std::move(out.texture));
  const auto fmt = plume::RenderFormat(format);
  plume::RenderTextureDesc desc = plume::RenderTextureDesc::Texture2D(w, h, 1, fmt);
  desc.flags |= plume::RenderTextureFlag::STORAGE | plume::RenderTextureFlag::UNORDERED_ACCESS;
  out.texture = s.device->createTexture(desc);
  if (!out.texture)
    return false;
  out.texture->setName("NBA generated frame");
  out.view = out.texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(fmt));
  if (out.slot == kInvalidDescriptor)
    out.slot = Video::AllocateTextureSlotLocked();
  if (!out.view || out.slot == kInvalidDescriptor)
    return false;
  Video::SetTextureSlotLocked(out.slot, out.texture.get(), out.view.get());
  out.layout = plume::RenderTextureLayout::UNKNOWN;
  out.w = w;
  out.h = h;
  out.format = format;
  RGPU_INFO("Frame generation: output {}x{}, format {}", w, h, format);
  return true;
}

} // namespace

bool FrameGenEnabled() { return CurrentKind() != Kind::kOff; }

uint64_t FrameGenGeneratedTotal() { return g_generated_total.load(std::memory_order_relaxed); }

void FrameGenNoteInputsLocked(const FrameGenFrame &inputs) {
  g_inputs = inputs;
  g_have_inputs = true;
}

// A new texture may be born at the address of the one that went, with the same size: comparing only the pointer would
// leave the destroyed image's view in the slots.
void FrameGenForgetInputsLocked() {
  g_have_inputs = false;
  ReducedInputs &r = TheReducedInputs();
  r.source_motion = r.source_depth = nullptr;
}

bool FrameGenPendingLocked() { return g_have_inputs && CurrentKind() != Kind::kOff; }

bool FrameGenHudlessImageLocked(const PresentImage &image, PresentImage *out) {
  const Hudless &hud = TheHudless();
  if (!g_hudless_taken || !hud.texture || hud.slot == kInvalidDescriptor || hud.w != image.width ||
      hud.h != image.height)
    return false;
  *out = PresentImage{};
  out->texture = hud.texture.get();
  out->descriptor = hud.slot;
  out->width = hud.w;
  out->height = hud.h;
  return true;
}

bool FrameGenRecordLocked(const PresentImage &image, PresentImage *generated, const PresentImage *hudless) {
  const Clock::time_point now = Clock::now();
  if (g_last_present != Clock::time_point{}) {
    const float ms = std::chrono::duration<float, std::milli>(now - g_last_present).count();
    g_interval_ms = std::clamp(g_interval_ms * 0.9f + std::clamp(ms, 4.0f, 50.0f) * 0.1f, 4.0f, 50.0f);
  }
  g_last_present = now;
  g_pace = false;
  ++g_presents;
  if (now >= g_report_at) {
    if (g_report_at != Clock::time_point{} && g_generated)
      RGPU_INFO("Frame generation: {} frames generated for {} of the game's in 10 s", g_generated, g_presents);
    g_generated = g_presents = 0;
    g_report_at = now + std::chrono::seconds(10);
  }
  const Kind kind = CurrentKind();
  const bool have = g_have_inputs;
  g_have_inputs = false;
  const bool hudless_taken = g_hudless_taken;
  g_hudless_taken = false;
  g_final_va = g_last_resolved_va;
  if (kind == Kind::kOff || !have || !image.texture || image.descriptor == kInvalidDescriptor) {
    g_had_inputs = false;
    return false;
  }
  auto &s = State();
  const uint32_t w = image.width, h = image.height;
  const uint32_t format = UpscaleTextureRenderFormat(image.texture);
  if (!w || !h || !format || !EnsureOutput(w, h, format))
    return false;
  Output &out = TheOutput();
  FrameGenFrame f = g_inputs;
  f.present_color = image.texture;
  const Hudless &hud = TheHudless();
  f.hudless = hudless_taken && hud.texture && hud.w == w && hud.h == h && hud.format == format ? hud.texture.get()
                                                                                                : nullptr;
  if (hudless)
    f.hudless = hudless->width == w && hudless->height == h ? hudless->texture : nullptr;
  f.output = out.texture.get();
  f.width = w;
  f.height = h;
  f.frame_ms = g_interval_ms;
  f.reset = f.reset || !g_had_inputs;
  f.frame_id = ++g_frame_id;
  g_had_inputs = true;

  // FSR's generation destroys the views of its last call's resources at its next call, where the recorded stream
  // plays: with no swapchain of its own to wait on, the list with that call has to have run by then.
  if (g_fg_slot != ~0u && g_fg_slot != s.frame)
    detail::WaitSlotLocked(s, g_fg_slot);
  g_fg_slot = s.frame;
  plume::RenderCommandList *cmd = s.command_list;
  if (image.layout && *image.layout != plume::RenderTextureLayout::SHADER_READ) {
    cmd->barriers(plume::RenderBarrierStage::COMPUTE,
                  plume::RenderTextureBarrier(image.texture, plume::RenderTextureLayout::SHADER_READ));
    *image.layout = plume::RenderTextureLayout::SHADER_READ;
  }
  cmd->barriers(plume::RenderBarrierStage::COMPUTE,
                plume::RenderTextureBarrier(out.texture.get(), plume::RenderTextureLayout::GENERAL));
  static const uint32_t kProfileLabel = gpu_profile::Label("frame generation");
  gpu_profile::Mark(s, kProfileLabel);
  if (!ReduceInputsLocked(f)) {
    g_had_inputs = false;
    cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                  plume::RenderTextureBarrier(out.texture.get(), plume::RenderTextureLayout::SHADER_READ));
    return false;
  }
  bool ok = false;
  if (kind == Kind::kDlss)
    ok = DlssFrameGenLocked(s.device.get(), cmd, f);
  if (!ok)
    ok = FsrFrameGenLocked(s.device.get(), cmd, f);
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(out.texture.get(), plume::RenderTextureLayout::SHADER_READ));
  out.layout = plume::RenderTextureLayout::SHADER_READ;
  if (!ok)
    return false;
  DumpLocked(f);
  *generated = image;
  generated->texture = out.texture.get();
  generated->layout = &out.layout;
  generated->descriptor = out.slot;
  g_pace = true;
  ++g_generated;
  g_generated_total.fetch_add(1, std::memory_order_relaxed);
  return true;
}

void FrameGenNoteResolveLocked(uint32_t surface_va) { g_last_resolved_va = surface_va; }

bool FrameGenWantsHudlessLocked(uint32_t surface_va, uint32_t primitive) {
  return g_have_inputs && !g_hudless_taken && surface_va && surface_va == g_final_va && primitive != 13 &&
         CurrentKind() != Kind::kOff;
}

plume::RenderTexture *FrameGenHudlessLocked(uint32_t w, uint32_t h, uint32_t format) {
  Hudless &hud = TheHudless();
  if (!hud.texture || hud.w != w || hud.h != h || hud.format != format) {
    if (hud.slot != kInvalidDescriptor)
      Video::FreeTextureSlotLocked(hud.slot);
    hud.slot = kInvalidDescriptor;
    Video::RetireLocked(std::move(hud.texture));
    plume::RenderTextureDesc desc = plume::RenderTextureDesc::Texture2D(w, h, 1, plume::RenderFormat(format));
    hud.texture = State().device->createTexture(desc);
    if (!hud.texture)
      return nullptr;
    hud.texture->setName("NBA frame before the HUD");
    hud.slot = Video::AllocateTextureSlotLocked();
    if (hud.slot != kInvalidDescriptor)
      Video::SetTextureSlotLocked(hud.slot, hud.texture.get(), nullptr);
    hud.w = w;
    hud.h = h;
    hud.format = format;
    RGPU_INFO("Frame generation: the frame before the HUD, {}x{}, format {}", w, h, format);
  }
  g_hudless_taken = true;
  return hud.texture.get();
}

void FrameGenPaceLocked() {
  if (!g_pace)
    return;
  g_pace = false;
  const auto until = Clock::now() + std::chrono::microseconds(int64_t(g_interval_ms * 500.0f));
  render_thread::WaitScope wait;
  std::this_thread::sleep_until(until);
}

} // namespace renut::gpu
