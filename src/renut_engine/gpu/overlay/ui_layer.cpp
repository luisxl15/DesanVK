/**
 * @file    gpu/overlay/ui_layer.cpp
 * @brief   NBA: SDK 0.13's ImGui layer over the game's frame.
 *
 * With Renut the SDK's GPU driver is the null one, which does not present: nobody drew the ImDrawData of the SDK's
 * windows (IUISystem). A thread of its own asks for the interface's frame (IUISystem::DrawOverlays) and keeps a copy;
 * Renut's presentation draws the last copy on the back buffer (Video::SetOverlayHook), without waiting for the
 * interface thread with the video lock held. The textures (ImGui's and those of whoever draws,
 * src/ui_layer/ui_layer.h) keep their pixels until the first presentation that uses them.
 */
#include "ui_layer/ui_layer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include <imgui.h>
#include <plume_render_interface.h>

#include <rex/module.h>
#include <rex/overlay_renderer.h>
#include <rex/ui/ui_system.h>

#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/backend/video_internal.h"
#include "renut_engine/gpu/log.h"

#include "host_shaders/overlay_ps.spirv.h"
#include "host_shaders/overlay_vs.spirv.h"
#if defined(_WIN32)
#include "host_shaders/overlay_ps.dxil.h"
#include "host_shaders/overlay_vs.dxil.h"
#endif

namespace renut::gpu {
namespace {

static_assert(sizeof(ImDrawVert) == 20, "ImDrawVert: position, uv and colour");
static_assert(sizeof(ImDrawIdx) == 2, "16-bit indices");

const plume::RenderInputSlot kVertexSlot(0, sizeof(ImDrawVert), plume::RenderInputSlotClassification::PER_VERTEX_DATA);

// A texture's data: pixels until the GPU receives them, then the texture and the slot.
struct TexData {
  uint32_t width = 0, height = 0;
  uint32_t sampler = kLinearClampSamplerSlot;
  std::vector<uint8_t> rgba;
  std::unique_ptr<plume::RenderTexture> texture;
  std::unique_ptr<plume::RenderTextureView> view;
  uint32_t slot = kInvalidDescriptor;
  bool failed = false;
  ~TexData();
};

std::mutex g_release_mutex;
struct Released {
  std::unique_ptr<plume::RenderTexture> texture;
  std::unique_ptr<plume::RenderTextureView> view;
  uint32_t slot;
};
std::vector<Released> g_released;

TexData::~TexData() {
  if (!texture && !view && slot == kInvalidDescriptor) return;
  std::lock_guard lock(g_release_mutex);
  g_released.push_back({std::move(texture), std::move(view), slot});
}

class TextureImpl final : public desanvk::ui::Texture {
 public:
  explicit TextureImpl(std::shared_ptr<TexData> data) : rex::ui::ImmediateTexture(data->width, data->height), data_(std::move(data)) {}
  const std::shared_ptr<TexData>& data() const { return data_; }

 private:
  std::shared_ptr<TexData> data_;
};

std::shared_ptr<TexData> MakeData(uint32_t width, uint32_t height, bool linear, const uint8_t* rgba) {
  auto d = std::make_shared<TexData>();
  d->width = width;
  d->height = height;
  d->sampler = linear ? kLinearClampSamplerSlot : kPointClampSamplerSlot;
  d->rgba.assign(rgba, rgba + size_t(width) * height * 4);
  return d;
}

// A frame of the interface, copied from the ImDrawData.
struct Frame {
  struct Draw {
    uint32_t list = 0;
    uint32_t count = 0;
    uint32_t index_offset = 0;
    int32_t base_vertex = 0;
    float clip[4] = {};  // in interface pixels
    std::shared_ptr<TexData> texture;
  };
  struct List {
    uint32_t first_vertex = 0, vertex_count = 0, first_index = 0, index_count = 0;
  };
  float display_pos[2] = {}, display_size[2] = {};
  std::vector<ImDrawVert> vertices;
  std::vector<ImDrawIdx> indices;
  std::vector<List> lists;
  std::vector<Draw> draws;
};

std::mutex g_frame_mutex;
std::shared_ptr<const Frame> g_latest;

// Receives the ImDrawData on the layer's thread: ImGui's textures and the copy of the frame.
class Snapshotter final : public rex::IOverlayRenderer {
 public:
  void RenderOverlays(ImDrawData& draw_data) override {
    if (draw_data.Textures) {
      for (ImTextureData* t : *draw_data.Textures) {
        if (t->Status == ImTextureStatus_WantCreate || t->Status == ImTextureStatus_WantUpdates) Upload(*t);
        else if (t->Status == ImTextureStatus_WantDestroy) Destroy(*t);
      }
    }
    auto frame = std::make_shared<Frame>();
    frame->display_pos[0] = draw_data.DisplayPos.x;
    frame->display_pos[1] = draw_data.DisplayPos.y;
    frame->display_size[0] = draw_data.DisplaySize.x;
    frame->display_size[1] = draw_data.DisplaySize.y;
    for (const ImDrawList* list : draw_data.CmdLists) {
      Frame::List l;
      l.first_vertex = uint32_t(frame->vertices.size());
      l.vertex_count = uint32_t(list->VtxBuffer.Size);
      l.first_index = uint32_t(frame->indices.size());
      l.index_count = uint32_t(list->IdxBuffer.Size);
      frame->vertices.insert(frame->vertices.end(), list->VtxBuffer.begin(), list->VtxBuffer.end());
      frame->indices.insert(frame->indices.end(), list->IdxBuffer.begin(), list->IdxBuffer.end());
      const uint32_t index = uint32_t(frame->lists.size());
      frame->lists.push_back(l);
      for (const ImDrawCmd& cmd : list->CmdBuffer) {
        if (cmd.UserCallback || !cmd.ElemCount) continue;
        Frame::Draw d;
        d.list = index;
        d.count = cmd.ElemCount;
        d.index_offset = cmd.IdxOffset;
        d.base_vertex = int32_t(cmd.VtxOffset);
        d.clip[0] = cmd.ClipRect.x - draw_data.DisplayPos.x;
        d.clip[1] = cmd.ClipRect.y - draw_data.DisplayPos.y;
        d.clip[2] = cmd.ClipRect.z - draw_data.DisplayPos.x;
        d.clip[3] = cmd.ClipRect.w - draw_data.DisplayPos.y;
        const ImTextureID id = cmd.GetTexID();
        if (id != ImTextureID_Invalid) d.texture = reinterpret_cast<TextureImpl*>(static_cast<uintptr_t>(id))->data();
        frame->draws.push_back(std::move(d));
      }
    }
    std::shared_ptr<const Frame> done(std::move(frame));
    std::lock_guard lock(g_frame_mutex);
    g_latest.swap(done);
  }

  void Clear() { textures_.clear(); }

 private:
  void Upload(ImTextureData& t) {
    const uint32_t w = uint32_t(t.Width), h = uint32_t(t.Height);
    if (!t.Pixels || !w || !h) return;
    std::vector<uint8_t> rgba(size_t(w) * h * 4);
    const auto* src = static_cast<const uint8_t*>(t.GetPixels());
    if (t.Format == ImTextureFormat_Alpha8) {
      for (size_t i = 0; i < size_t(w) * h; ++i) {
        rgba[i * 4 + 0] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = 0xFF;
        rgba[i * 4 + 3] = src[i];
      }
    } else {
      std::memcpy(rgba.data(), src, rgba.size());
    }
    auto tex = std::make_unique<TextureImpl>(MakeData(w, h, true, rgba.data()));
    t.SetTexID(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(tex.get())));
    t.SetStatus(ImTextureStatus_OK);
    // The previous one goes when the last frame using it is replaced (the frame holds the TexData).
    textures_[&t] = std::move(tex);
  }
  void Destroy(ImTextureData& t) {
    textures_.erase(&t);
    t.SetTexID(ImTextureID_Invalid);
    t.SetStatus(ImTextureStatus_Destroyed);
  }

  std::unordered_map<ImTextureData*, std::unique_ptr<TextureImpl>> textures_;
};

struct Resources {
  bool ready = false, failed = false;
  std::unique_ptr<plume::RenderShader> vs, ps;
  std::unique_ptr<plume::RenderPipeline> pipeline;
  std::unique_ptr<plume::RenderTexture> white;
  std::unique_ptr<plume::RenderTextureView> white_view;
  uint32_t white_slot = kInvalidDescriptor;
};
Resources g_res;

bool UploadLocked(TexData& d) {
  plume::RenderDevice* device = Video::Device();
  auto texture = device->createTexture(
      plume::RenderTextureDesc::Texture2D(d.width, d.height, 1, plume::RenderFormat::R8G8B8A8_UNORM));
  if (!texture) return false;
  texture->setName("NBA UI texture");
  auto view = texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(plume::RenderFormat::R8G8B8A8_UNORM));
  if (!view || !Video::UploadRGBA8Locked(texture.get(), d.width, d.height, d.rgba.data())) return false;
  const uint32_t slot = Video::AllocateTextureSlotLocked();
  if (slot == kInvalidDescriptor) return false;
  Video::SetTextureSlotLocked(slot, texture.get(), view.get());
  d.texture = std::move(texture);
  d.view = std::move(view);
  d.slot = slot;
  return true;
}

bool EnsureResourcesLocked() {
  if (g_res.ready || g_res.failed) return g_res.ready;
  plume::RenderDevice* device = Video::Device();
  if (!device || !State().utility_layout) return false;
  g_res.failed = true;
  g_res.vs = CreateHostShader(device, RENUT_HOST_SHADER(overlay_vs), "overlay_vs");
  g_res.ps = CreateHostShader(device, RENUT_HOST_SHADER(overlay_ps), "overlay_ps");
  if (!g_res.vs || !g_res.ps) return false;
  const plume::RenderInputElement elements[] = {
      plume::RenderInputElement("POSITION", 0, 0, plume::RenderFormat::R32G32_FLOAT, 0, 0),
      plume::RenderInputElement("TEXCOORD", 0, 1, plume::RenderFormat::R32G32_FLOAT, 0, 8),
      plume::RenderInputElement("COLOR", 0, 2, plume::RenderFormat::R8G8B8A8_UNORM, 0, 16),
  };
  plume::RenderGraphicsPipelineDesc desc;
  desc.pipelineLayout = State().utility_layout.get();
  desc.vertexShader = g_res.vs.get();
  desc.pixelShader = g_res.ps.get();
  desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
  desc.cullMode = plume::RenderCullMode::NONE;
  desc.renderTargetCount = 1;
  desc.renderTargetFormat[0] = detail::kSwapChainFormat;  // the swapchain's format (video.cpp)
  desc.renderTargetBlend[0] = plume::RenderBlendDesc::AlphaBlend();
  desc.depthTargetFormat = plume::RenderFormat::UNKNOWN;
  desc.inputSlots = &kVertexSlot;
  desc.inputSlotsCount = 1;
  desc.inputElements = elements;
  desc.inputElementsCount = 3;
  g_res.pipeline = device->createGraphicsPipeline(desc);
  if (!g_res.pipeline) {
    RGPU_ERROR("UI layer: pipeline creation failed");
    return false;
  }
  TexData white;
  white.width = white.height = 1;
  white.rgba = {0xFF, 0xFF, 0xFF, 0xFF};
  if (!UploadLocked(white)) return false;
  g_res.white = std::move(white.texture);
  g_res.white_view = std::move(white.view);
  g_res.white_slot = white.slot;
  white.slot = kInvalidDescriptor;
  g_res.failed = false;
  g_res.ready = true;
  return true;
}

void ReleaseLocked() {
  std::vector<Released> released;
  {
    std::lock_guard lock(g_release_mutex);
    released.swap(g_released);
  }
  for (Released& r : released) {
    if (r.slot != kInvalidDescriptor) Video::FreeTextureSlotLocked(r.slot);
    Video::RetireLocked(std::move(r.view));
    Video::RetireLocked(std::move(r.texture));
  }
}

uint32_t SlotLocked(TexData* d) {
  if (!d) return g_res.white_slot;
  if (!d->texture && !d->failed) {
    d->failed = !UploadLocked(*d);
    d->rgba.clear();
    d->rgba.shrink_to_fit();
  }
  return d->failed ? g_res.white_slot : d->slot;
}

// At the presentation (video lock held): the last copy onto the back buffer.
void DrawLatestLocked(plume::RenderCommandList* cmd, plume::RenderFramebuffer* fb, uint32_t width, uint32_t height) {
  ReleaseLocked();
  std::shared_ptr<const Frame> frame;
  {
    std::lock_guard lock(g_frame_mutex);
    frame = g_latest;
  }
  if (!cmd || !frame || frame->draws.empty() || frame->display_size[0] <= 0 || frame->display_size[1] <= 0 ||
      !width || !height || !EnsureResourcesLocked())
    return;
  cmd->setFramebuffer(fb);
  cmd->setViewports(plume::RenderViewport(0.0f, 0.0f, float(width), float(height)));
  cmd->setGraphicsPipelineLayout(State().utility_layout.get());
  cmd->setGraphicsDescriptorSet(State().texture_set.get(), 0);
  cmd->setGraphicsDescriptorSet(State().sampler_set.get(), 1);
  cmd->setPipeline(g_res.pipeline.get());
  // Interface coordinates -> clip space (y down); the window may have another size in pixels.
  const float to_x = float(width) / frame->display_size[0];
  const float to_y = float(height) / frame->display_size[1];
  UploadRing& uploads = Video::UploadsLocked();
  uint32_t bound = UINT32_MAX;
  bool ok = false;
  for (const Frame::Draw& d : frame->draws) {
    if (d.list != bound) {
      bound = d.list;
      ok = false;
      const Frame::List& l = frame->lists[d.list];
      const UploadAllocation v = uploads.Upload(frame->vertices.data() + l.first_vertex,
                                                sizeof(ImDrawVert) * uint64_t(l.vertex_count), 16);
      const UploadAllocation i = uploads.Upload(frame->indices.data() + l.first_index,
                                                sizeof(ImDrawIdx) * uint64_t(l.index_count), 16);
      if (!v || !i) continue;
      const plume::RenderVertexBufferView vview(v.ref, v.size);
      cmd->setVertexBuffers(0, &vview, 1, &kVertexSlot);
      const plume::RenderIndexBufferView iview(i.ref, i.size, plume::RenderFormat::R16_UINT);
      cmd->setIndexBuffer(&iview);
      ok = true;
    }
    if (!ok) continue;
    const int32_t left = std::clamp(int32_t(d.clip[0] * to_x), 0, int32_t(width));
    const int32_t top = std::clamp(int32_t(d.clip[1] * to_y), 0, int32_t(height));
    const int32_t right = std::clamp(int32_t(d.clip[2] * to_x + 0.5f), left, int32_t(width));
    const int32_t bottom = std::clamp(int32_t(d.clip[3] * to_y + 0.5f), top, int32_t(height));
    if (right <= left || bottom <= top) continue;
    cmd->setScissors(plume::RenderRect(left, top, right, bottom));
    UtilityPush push{};
    push.scale[0] = 2.0f / frame->display_size[0];
    push.scale[1] = -2.0f / frame->display_size[1];
    push.translate[0] = -1.0f - frame->display_pos[0] * push.scale[0];
    push.translate[1] = 1.0f - frame->display_pos[1] * push.scale[1];
    push.texture_index = SlotLocked(d.texture.get());
    push.sampler_index = d.texture ? d.texture->sampler : kLinearClampSamplerSlot;
    cmd->setGraphicsPushConstants(0, &push, 0, sizeof(push));
    cmd->drawIndexedInstanced(d.count, 1, d.index_offset, d.base_vertex, 0);
  }
  cmd->setScissors(plume::RenderRect(0, 0, int32_t(width), int32_t(height)));
}

std::thread g_thread;
std::atomic<bool> g_stop{false};

void Loop() {
  Snapshotter snap;
  rex::detail::AppInterfaceSlot<rex::ui::IUISystem> slot;
  while (!g_stop.load()) {
    rex::ui::IUISystem* ui = slot.Get();
    if (ui && ui->HasDialogs()) {
      ui->DrawOverlays(snap);
    } else {
      std::lock_guard lock(g_frame_mutex);
      g_latest.reset();
    }
#if defined(__ANDROID__)
    std::this_thread::sleep_for(std::chrono::milliseconds(16));  // the game's screen is 60 Hz: twice that would only waste battery
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(8));
#endif
  }
  {
    std::lock_guard lock(g_frame_mutex);
    g_latest.reset();
  }
  snap.Clear();
}

}  // namespace
}  // namespace renut::gpu

namespace desanvk::ui {

std::unique_ptr<Texture> CreateTexture(uint32_t width, uint32_t height, bool linear, const uint8_t* rgba) {
  if (!rgba || !width || !height) return nullptr;
  return std::make_unique<renut::gpu::TextureImpl>(renut::gpu::MakeData(width, height, linear, rgba));
}

void StartLayer() {
  if (renut::gpu::g_thread.joinable()) return;
  renut::gpu::Video::SetOverlayHook(&renut::gpu::DrawLatestLocked);
  renut::gpu::g_stop = false;
  renut::gpu::g_thread = std::thread(renut::gpu::Loop);
}

void StopLayer() {
  if (!renut::gpu::g_thread.joinable()) return;
  renut::gpu::g_stop = true;
  renut::gpu::g_thread.join();
  renut::gpu::Video::SetOverlayHook({});
}

}  // namespace desanvk::ui
