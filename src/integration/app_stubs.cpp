// Parts of other programs that the engine calls and that this one does not have (console mode, frame capture).
#include <atomic>
#include <cstdint>
#include <functional>

#include <string>

#include <rex/cvar.h>

#include "me/sa2_render_mode.h"

REXCVAR_DECLARE(std::string, renut_resolution);
#include "sa2_capture.h"

std::atomic<uint64_t> g_sa2_game_frames{0};

namespace sa2::render {
uint32_t WantedScaleQuarters() { return 4; }
uint32_t ScaleQuartersOf(bool) { return 4; }
bool Docked() { return true; }
// The engine follows a "console mode" (sa2_renut_dock_resolution, on) and takes the height from here; with no such
// mode, the height is renut_resolution's (it takes effect at the next frame, LatchResolutionScaleLocked).
int32_t RenderHeightOf(bool) {
  const std::string& r = REXCVAR_GET(renut_resolution);
  return r == "360p"    ? 360
         : r == "480p"  ? 480
         : r == "540p"  ? 540
         : r == "900p"  ? 900
         : r == "1080p" ? 1080
         : r == "1440p" ? 1440
         : r == "4K"    ? 2160
                        : 720;
}
void ToggleDocked() {}
void OnPresented(uint64_t) {}
uint32_t MsaaSamples() { return 1; }
void NoteRescale() {}
void NoteMsaaUse(uint64_t) {}
void RegisterKeys() {}
}  // namespace sa2::render

namespace sa2::capture {
void Start(std::function<rex::ui::Presenter*()>) {}
void StartWithSource(std::function<bool(rex::ui::RawImage&)>) {}
bool RenutLockstepOn() { return false; }
void RenutLockstepFrame(uint64_t, const rex::ui::RawImage*) {}
void Stop() {}
void BeforeFlip() {}
}  // namespace sa2::capture

// The "enhancements" (keys with a periodic report): here each one is simply worth its own key's value.
#include "cpu/sa2_enhancements.h"
namespace sa2::enh {
bool Register(Enhancement* e) {
  e->active = e->own && e->own();
  return true;
}
void Resolve() {}
bool CpuMaster() { return true; }
bool NonCpuMaster() { return true; }
void StartReport() {}
void VerifyCheck(uint64_t) {}
void VerifyDifference() {}
bool VerifyMode() { return false; }
void CodegenChecksInit() {}
void CodegenChecksReport(int) {}
void FormsSelfCheck() {}
void ApplyGpuBoost() {}
bool GuestCodeMatches(const uint8_t*, uint32_t, uint32_t, uint64_t, const char*) { return true; }
}  // namespace sa2::enh
