// Connects the renderer to NBA Street on ReXGlue 0.13.
// - The hooks the renderer shares with the program (BANJO_RENUT_HOOK_SHARED): Swap and the two Draws. With the renderer
//   active they go to its side; without it, to the game's original function.
// - CBlocker::Check (0x824CD200), the wait for the GPU: the renderer answers for its own GPU.
// - The renderer's Video starts once the SDK's window exists; the SDK keeps the "null" GPU driver.
#include <atomic>
#include <chrono>
#include <thread>

#include <rex/hook.h>
#include <rex/gpu/graphics_system.h>

#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/backend/video.h"
#include "desanvk/app.h"
#include "renut_engine/gpu/render/frame_gen.h"
#include "renut_engine/gpu/render/draw.h"  // PostAa
#include "renut_engine/gpu/render/upscale.h"
#include "integration/desanvk.h"
#include "integration/status.h"
#include "renut_engine/gpu/banjo_renut_select.h"
#include "renut_engine/gpu/log.h"
#include "ui_layer/ui_layer.h"

#include <cstdlib>
#include <imgui.h>
#include <rex/module.h>
#include <rex/ui/ui_system.h>

extern "C" void renut_native_sub_824CD200(PPCContext& ctx, uint8_t* base);
extern "C" void renut_native_sub_824CDE38(PPCContext& ctx, uint8_t* base);
extern "C" void renut_native_sub_824C88D8(PPCContext& ctx, uint8_t* base);
extern "C" void renut_native_sub_824C8CC0(PPCContext& ctx, uint8_t* base);

namespace desanvk {
std::atomic<rex::gpu::IGraphicsSystem*> g_graphics{nullptr};

bool Active() { return ::banjo::renut_gpu::Active(); }

// DESANVK_UI_TEST=1: a test ImGui window (checks the interface layer over the frame).
namespace {
class TestDialog final : public rex::ui::DialogBase {
 public:
  bool Draw(ImGuiIO&) override {
    ImGui::SetNextWindowPos(ImVec2(40, 40), ImGuiCond_Always);
    ImGui::Begin("Layer test", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::Text("The SDK's ImGui layer drawn by DesanVK");
    ImGui::Text("%.1f fps", ImGui::GetIO().Framerate);
    ImGui::End();
    return true;
  }
};
void AddTestDialog() {
  rex::detail::AppInterfaceSlot<rex::ui::IUISystem> slot;
  if (auto* ui = slot.Get()) ui->AddDialog(std::make_unique<TestDialog>());
  else RGPU_WARN("DESANVK_UI_TEST: no IUISystem");
}
}  // namespace

// Creates the renderer's device when the game's window appears (up to 10 s).
void Start(rex::gpu::IGraphicsSystem* graphics) {
  g_graphics = graphics;
  if (!Active()) return;
  std::thread([] {
    for (int i = 0; i < 200; ++i) {
      if (::renut::gpu::Video::CreateHostDevice()) {
        RGPU_INFO("DesanVK: active");
        desanvk::ui::StartLayer();
        if (const char* t = std::getenv("DESANVK_UI_TEST"); t && *t == '1') AddTestDialog();
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    RGPU_ERROR("DesanVK: the game window was not found");
  }).detach();
}

Status ReadStatus() {
  Status e;
  e.native = Active();
  if (auto* g = g_graphics.load(std::memory_order_relaxed)) {
    const auto st = g->GetFrameStats();
    e.fps = st.fps;
    e.frame_ms = st.frame_time_ms;
    e.frames = st.frame_count;
  }
  if (!e.native) return e;
  using ::renut::gpu::UpscalerKind;
  e.vulkan = ::renut::gpu::IsVulkan();
  switch (::renut::gpu::UpscalerRanLastFrame()) {
    case UpscalerKind::kOff: e.upscaler = "off"; break;
    case UpscalerKind::kBilinear: e.upscaler = "bilinear"; break;
    case UpscalerKind::kFsr: e.upscaler = "fsr"; break;
    case UpscalerKind::kFsr4: e.upscaler = "fsr4"; break;
    case UpscalerKind::kDlss: e.upscaler = "dlss"; break;
    case UpscalerKind::kXess: e.upscaler = "xess"; break;
    case UpscalerKind::kFxaa: e.upscaler = "fxaa"; break;
    case UpscalerKind::kSmaa: e.upscaler = "smaa"; break;
  }
  e.input_scale = ::renut::gpu::UpscaleInputScale().Factor();
  e.output_scale = ::renut::gpu::UpscaleOutputScale().Factor();
  e.widening = ::renut::gpu::UpscaleOutputScale().Widening();
  e.samples = ::renut::gpu::MainViewSamplesOverride();
  switch (::renut::gpu::UpscalePostAa()) {
    case ::renut::gpu::PostAa::kFxaa: e.upscaler_aa = "fxaa"; break;
    case ::renut::gpu::PostAa::kSmaa: e.upscaler_aa = "smaa"; break;
    default: e.upscaler_aa = ""; break;
  }
  e.smaa = ::renut::gpu::SmaaAvailable();
  e.generated = ::renut::gpu::FrameGenGeneratedTotal();
  return e;
}

void Stop() {
  desanvk::ui::StopLayer();
  if (Active()) ::renut::gpu::Video::BeginShutdown();
}
}  // namespace desanvk


REX_EXTERN(__imp__sub_824CDE38);
REX_HOOK_RAW(sub_824CDE38) {  // D3DDevice_Swap
  if (desanvk::Active()) {
    renut_native_sub_824CDE38(ctx, base);
    if (auto* g = desanvk::g_graphics.load(std::memory_order_relaxed)) g->ReportFrame();
    // A menu open: the game stops here, and the last frame comes back blurred, with the menu over it, through the
    // render queue.
    if (auto* hold = desanvk::app::Get().hold_while_paused) hold(
        [] {
          ::renut::gpu::render_thread::QueueUnlocked([] { ::renut::gpu::Video::PresentPaused(true); });
          ::renut::gpu::render_thread::Drain();
        },
        [] {
          ::renut::gpu::render_thread::QueueUnlocked([] { ::renut::gpu::Video::PresentPaused(false); });
          ::renut::gpu::render_thread::Drain();
        });
    return;
  }
  __imp__sub_824CDE38(ctx, base);
  // Emulated GPU: the SDK's presenter keeps drawing the menus over the last frame; only the game is held.
  if (auto* hold = desanvk::app::Get().hold_while_paused) hold(nullptr, nullptr);
}


REX_EXTERN(__imp__sub_824C88D8);
REX_HOOK_RAW(sub_824C88D8) {  // D3DDevice_DrawVertices
  if (desanvk::Active()) {
    if (auto* count = desanvk::app::Get().count_draw) count();
    renut_native_sub_824C88D8(ctx, base);
    return;
  }
  __imp__sub_824C88D8(ctx, base);
}

REX_EXTERN(__imp__sub_824C8CC0);
REX_HOOK_RAW(sub_824C8CC0) {  // D3DDevice_DrawIndexedVertices
  if (desanvk::Active()) {
    if (auto* count = desanvk::app::Get().count_draw) count();
    renut_native_sub_824C8CC0(ctx, base);
    return;
  }
  __imp__sub_824C8CC0(ctx, base);
}

REX_EXTERN(__imp__sub_824CD200);
REX_HOOK_RAW(sub_824CD200) {  // CBlocker::Check: 1 while the GPU has not reached the awaited point
  if (desanvk::Active()) renut_native_sub_824CD200(ctx, base);
  else __imp__sub_824CD200(ctx, base);
  if (auto* count = desanvk::app::Get().count_gpu_wait) count(ctx.r3.u32 == 1);
}
