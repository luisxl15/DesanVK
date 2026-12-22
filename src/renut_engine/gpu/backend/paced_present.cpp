/**
 * @file    gpu/backend/paced_present.cpp
 * @brief   NBA: ver paced_present.h.
 */
#include "renut_engine/gpu/backend/paced_present.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include <plume_vulkan.h>

#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/log.h"

namespace renut::gpu::paced {

namespace {

using Clock = std::chrono::steady_clock;
using Ms = std::chrono::duration<double, std::milli>;

struct Item {
  VkFence done = VK_NULL_HANDLE;  // a GPU terminou a submissao
  uint32_t image[2] = {};         // the generated one, the game's
  bool measure_only = false;
  bool generated = false;  // measure_only: which of the two
  double held_ms = 0.0;    // the render thread held waiting for a swapchain image, that is, by this pacing
};

// The time between one image and the next on screen, split by which comes first.
struct Gaps {
  double sum[2] = {}, sq[2] = {};
  uint32_t n[2] = {};
  void Add(int kind, double ms) {
    sum[kind] += ms;
    sq[kind] += ms * ms;
    ++n[kind];
  }
};

struct Pacer {
  std::unique_ptr<plume::RenderCommandQueue> queue;
  bool tried = false;
  std::thread thread;
  std::mutex mutex;
  std::condition_variable wake, idle;
  std::deque<Item> items;
  bool busy = false, stop = false;
  std::vector<VkFence> fences;  // livres
  std::mutex swap;              // the swapchain: acquire (render) and present (thread)
  double held_ms = 0.0;         // of the frame being recorded (render thread only)
};
Pacer &ThePacer() {
  static Pacer &p = *new Pacer;  // never destroyed: it would die after the device
  return p;
}

plume::VulkanSwapChain *Swap(VideoState &s) { return static_cast<plume::VulkanSwapChain *>(s.swap_chain.get()); }
VkDevice Device(VideoState &s) { return static_cast<plume::VulkanDevice *>(s.device.get())->vk; }

// Windows' sleep wakes up to ~1 ms late: sleep until close and yield for the rest.
void WaitUntil(Clock::time_point until) {
  const auto coarse = until - std::chrono::microseconds(1500);
  if (coarse > Clock::now())
    std::this_thread::sleep_until(coarse);
  while (Clock::now() < until)
    std::this_thread::yield();
}

void Present(VideoState &s, Pacer &p, uint32_t image) {
  auto *queue = static_cast<plume::VulkanCommandQueue *>(p.queue.get());
  VkSemaphore wait = static_cast<plume::VulkanCommandSemaphore *>(s.present_semaphores[image].get())->vk;
  VkResult res;
  {
    std::lock_guard swap(p.swap);
    VkPresentInfoKHR info = {};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.swapchainCount = 1;
    info.pSwapchains = &Swap(s)->vk;
    info.pImageIndices = &image;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &wait;
    std::lock_guard lock(*queue->queue->mutex);
    res = vkQueuePresentKHR(queue->queue->vk, &info);
  }
  if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR)
    s.resize_requested.store(true, std::memory_order_release);
}

void Report(Gaps &gaps, Clock::time_point &since, bool measured) {
  const auto now = Clock::now();
  if (now - since < std::chrono::seconds(10))
    return;
  since = now;
  if (gaps.n[0] > 10 && gaps.n[1] > 10) {
    double mean[2], dev[2];
    for (int k = 0; k < 2; ++k) {
      mean[k] = gaps.sum[k] / gaps.n[k];
      dev[k] = std::sqrt(std::max(0.0, gaps.sq[k] / gaps.n[k] - mean[k] * mean[k]));
    }
    RGPU_INFO("Frame generation: pace{}: generated shown {:.2f} ms (+-{:.2f}), the game's {:.2f} ms (+-{:.2f}), {} pairs",
              measured ? " (render queue)" : "", mean[0], dev[0], mean[1], dev[1], gaps.n[0]);
  }
  gaps = Gaps{};
}

void Loop() {
  VideoState &s = State();
  Pacer &p = ThePacer();
  Clock::time_point last_done{}, last_shown{}, since = Clock::now();
  double interval = 33.3;
  Gaps gaps;
  for (;;) {
    Item item;
    {
      std::unique_lock lock(p.mutex);
      p.busy = false;
      p.idle.notify_all();
      p.wake.wait(lock, [&] { return p.stop || !p.items.empty(); });
      if (p.items.empty())
        return;
      item = p.items.front();
      p.items.pop_front();
      p.busy = true;
    }
    vkWaitForFences(Device(s), 1, &item.done, VK_TRUE, UINT64_MAX);
    const auto done = Clock::now();
    vkResetFences(Device(s), 1, &item.done);
    {
      std::lock_guard lock(p.mutex);
      p.fences.push_back(item.done);
    }
    const bool recent = last_shown.time_since_epoch().count() != 0 && done - last_shown < std::chrono::milliseconds(200);
    if (item.measure_only) {
      if (recent)  // the time since the previous image was its time on screen
        gaps.Add(item.generated ? 1 : 0, Ms(done - last_shown).count());
      last_shown = done;
      Report(gaps, since, true);
      continue;
    }
    if (recent && last_done.time_since_epoch().count() != 0) {
      // Without the wait this pacing imposed on the render thread: with it the estimate would measure itself, and
      // would only fall some 5% a turn (the game stayed stuck near the initial 33 ms, and again after every hitch).
      const double ms = std::clamp(Ms(done - last_done).count() - item.held_ms, 2.0, 100.0);
      interval += (ms - interval) * 0.15;
    }
    last_done = done;
    const auto half = std::chrono::duration_cast<Clock::duration>(Ms(interval * 0.5));
    // The generated one: as soon as it is ready, but not right behind the previous game frame; a little less than half
    // recovers the delay.
    if (recent)
      WaitUntil(std::min(std::max(done, last_shown + half * 9 / 10), done + half));
    auto shown = Clock::now();
    if (recent)
      gaps.Add(1, Ms(shown - last_shown).count());
    Present(s, p, item.image[0]);
    last_shown = shown;
    WaitUntil(last_shown + half);
    shown = Clock::now();
    gaps.Add(0, Ms(shown - last_shown).count());
    Present(s, p, item.image[1]);
    last_shown = shown;
    Report(gaps, since, false);
  }
}

// A fence that signals when the render queue finishes everything it has received (the frame's belongs to the frame
// ring).
VkFence FenceAfterSubmitted(VideoState &s, Pacer &p) {
  VkFence fence = VK_NULL_HANDLE;
  {
    std::lock_guard lock(p.mutex);
    if (!p.fences.empty()) {
      fence = p.fences.back();
      p.fences.pop_back();
    }
  }
  if (!fence) {
    VkFenceCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateFence(Device(s), &info, nullptr, &fence) != VK_SUCCESS)
      return VK_NULL_HANDLE;
  }
  auto *queue = static_cast<plume::VulkanCommandQueue *>(s.queue.get());
  std::lock_guard lock(*queue->queue->mutex);
  vkQueueSubmit(queue->queue->vk, 0, nullptr, fence);
  return fence;
}

void Push(Pacer &p, const Item &item) {
  std::lock_guard lock(p.mutex);
  if (!p.thread.joinable())
    p.thread = std::thread(Loop);
  p.items.push_back(item);
  p.wake.notify_one();
}

} // namespace

bool AvailableLocked(VideoState &s) {
  Pacer &p = ThePacer();
  if (!p.tried) {
    p.tried = true;
    static const bool off = std::getenv("DESANVK_FG_PACER") && std::getenv("DESANVK_FG_PACER")[0] == '0';
    if (IsVulkan() && s.device && s.queue && !off) {
      p.queue = s.device->createCommandQueue(plume::RenderCommandListType::DIRECT);
      auto *mine = static_cast<plume::VulkanCommandQueue *>(p.queue.get());
      auto *render = static_cast<plume::VulkanCommandQueue *>(s.queue.get());
      if (!mine || mine->queue == render->queue || mine->familyIndex != render->familyIndex)
        p.queue.reset();
    }
    RGPU_INFO("Frame generation: present queue {}", p.queue ? "of its own" : "not available, the render queue's");
  }
  return p.queue != nullptr;
}

bool SetImageCountLocked(VideoState &s, uint32_t count) {
  static uint32_t applied = 0;
  if (applied == count || (!applied && count != kImages))
    return false;
  applied = count;
  Swap(s)->desc.textureCount = count;
  return true;
}

bool AcquireLocked(VideoState &s, plume::RenderCommandSemaphore *signal, uint32_t *index) {
  Pacer &p = ThePacer();
  render_thread::WaitScope wait;
  VkSemaphore semaphore = static_cast<plume::VulkanCommandSemaphore *>(signal)->vk;
  const auto asked = Clock::now();
  bool waited = false;
  for (;;) {
    VkResult res;
    {
      std::lock_guard swap(p.swap);
      res = vkAcquireNextImageKHR(Device(s), Swap(s)->vk, 0, semaphore, VK_NULL_HANDLE, index);
    }
    if (res == VK_SUCCESS || res == VK_SUBOPTIMAL_KHR) {
      if (waited)
        p.held_ms += Ms(Clock::now() - asked).count();
      return true;
    }
    if (res != VK_NOT_READY && res != VK_TIMEOUT)
      return false;
    waited = true;
    std::this_thread::sleep_for(std::chrono::microseconds(300));
  }
}

void QueuePairLocked(VideoState &s, uint32_t generated, uint32_t real) {
  Pacer &p = ThePacer();
  Item item;
  item.done = FenceAfterSubmitted(s, p);
  item.image[0] = generated;
  item.image[1] = real;
  item.held_ms = p.held_ms;
  p.held_ms = 0.0;
  if (item.done)
    Push(p, item);
}

void MeasureLocked(VideoState &s, bool generated) {
  static const bool on = std::getenv("DESANVK_FG_MEASURE") != nullptr;
  if (!on || !IsVulkan())
    return;
  Pacer &p = ThePacer();
  Item item;
  item.done = FenceAfterSubmitted(s, p);
  item.measure_only = true;
  item.generated = generated;
  if (item.done)
    Push(p, item);
}

void Drain() {
  Pacer &p = ThePacer();
  std::unique_lock lock(p.mutex);
  if (p.thread.joinable())
    p.idle.wait(lock, [&] { return p.items.empty() && !p.busy; });
}

void WaitQueuesLocked(VideoState &s) {
  if (!IsVulkan())
    return;
  for (plume::RenderCommandQueue *any : {s.queue.get(), ThePacer().queue.get()}) {
    if (!any)
      continue;
    auto *queue = static_cast<plume::VulkanCommandQueue *>(any);
    std::lock_guard lock(*queue->queue->mutex);
    vkQueueWaitIdle(queue->queue->vk);
  }
}

void Stop() {
  Pacer &p = ThePacer();
  {
    std::lock_guard lock(p.mutex);
    if (!p.thread.joinable())
      return;
    p.stop = true;
    p.wake.notify_one();
  }
  p.thread.join();
}

} // namespace renut::gpu::paced
