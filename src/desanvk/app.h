// The contract between the renderer and the program that uses it. Everything is optional: a null pointer only turns off
// that one feature. Fill Get() before desanvk::Start (src/integration/desanvk.h); nothing here may change after that.
#pragma once

#include <cstdint>
#include <functional>

namespace desanvk::app {

struct Program {
  // A scene is running whose simulation does not depend on the frame rate: the 60 fps limit is lifted
  // (renut_unlock_fps). Without it the game always stays at the presentation interval it asked for.
  bool (*frame_rate_is_free)() = nullptr;

  // Simulation steps since the start: only for the pacing report in the log, every 10 s.
  uint64_t (*simulation_steps)() = nullptr;

  // Called on the game thread after every frame. With a menu open, hold the thread in here and call `frame` every
  // ~16 ms (it presents the last image again, blurred, with the interface over it) and `end` when the menu closes.
  void (*hold_while_paused)(const std::function<void()>& frame, const std::function<void()>& end) = nullptr;

  // Counters, for measurements.
  void (*count_draw)() = nullptr;
  void (*count_gpu_wait)(bool still_waiting) = nullptr;

  // Android only (not tested on a device in this form).
  void (*before_vulkan)() = nullptr;                              // to pick another driver
  void (*vulkan_created)(void* gpu, void* properties2) = nullptr;  // VkPhysicalDevice, vkGetPhysicalDeviceProperties2
  void (*frame_presented)() = nullptr;
  void (*render_thread_started)() = nullptr;                      // on the thread itself, once (priority, ADPF)
  void (*game_frame)() = nullptr;                                 // on the game thread, at every Swap
};

inline Program& Get() {
  static Program p;
  return p;
}

inline bool FrameRateIsFree() { return Get().frame_rate_is_free && Get().frame_rate_is_free(); }
inline uint64_t SimulationSteps() { return Get().simulation_steps ? Get().simulation_steps() : 0; }

}  // namespace desanvk::app
