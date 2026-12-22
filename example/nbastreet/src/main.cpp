// The smallest program that connects DesanVK to a rexglue 0.13 project.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include <rex/app/title_app.h>
#include <rex/gpu/graphics_system.h>
#include <rex/path_settings.h>
#include <rex/settings_registry.h>

#include "desanvk/app.h"
#include "generated/default/nbastreet_init.h"
#include "integration/desanvk.h"
#include "integration/options.h"

void ConnectRenderer();
uint64_t DrawsSinceLastCall();

class NbastreetApp : public rex::app::TitleApp {
 public:
  NbastreetApp() : TitleApp("nbastreet", kPPCImageConfig) {}

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    ConnectRenderer();
    // Before the first call to Active(): the file may pick the renderer (sa2_renderer).
    desanvk::options::Load(desanvk::options::FileFor(REX_PATHS().config_file.Get()));
    // DesanVK draws: the SDK receives the video calls and does not emulate the GPU.
    if (desanvk::Active()) (void)settings.SetText(rex::SettingLayer::kTitle, "gpu.driver", "null");
    return TitleApp::OnConfigure(settings);
  }

  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override {
    desanvk::Start(&GetGraphics());
    if (const char* file = std::getenv("DESANVK_PERF_LOG"); file && *file) Measure(file);
    return TitleApp::OnTitleLaunch(title);
  }

  void OnStop() override {
    desanvk::Stop();
    TitleApp::OnStop();
    stopping_ = true;
    if (measuring_.joinable()) measuring_.join();
  }

 private:
  // One row per second, in the format tools/fps_summary.py reads.
  void Measure(std::string file) {
    measuring_ = std::thread([this, file] {
      FILE* f = std::fopen(file.c_str(), "w");
      if (!f) return;
      std::fprintf(f, "t,fps,frame_ms,frames,draws,in_game,steps\n");
      const auto start = std::chrono::steady_clock::now();
      while (!stopping_) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const auto st = GetGraphics().GetFrameStats();
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::fprintf(f, "%.3f,%.1f,%.2f,%llu,%llu,%d,%llu\n", t, st.fps, st.frame_time_ms,
                     (unsigned long long)st.frame_count, (unsigned long long)DrawsSinceLastCall(),
                     int(desanvk::app::FrameRateIsFree()), (unsigned long long)desanvk::app::SimulationSteps());
        std::fflush(f);
      }
      std::fclose(f);
    });
  }

  std::thread measuring_;
  std::atomic<bool> stopping_{false};
};

REX_TITLE_APP(NbastreetApp)
