/**
 * @file    gpu/backend/paced_present.h
 * @brief   NBA: the presentation of frame generation on Vulkan. The generated frame and the game's leave in a single
 *          submission, each in its own swapchain image; a thread of its own shows the generated one when the GPU
 *          finishes and the game's half an interval later, through a separate present queue (on the render queue it
 *          would only leave after the next frame's work, right behind the generated one again).
 */
#pragma once

#include <cstdint>

#include "renut_engine/gpu/backend/video.h"

namespace renut::gpu::paced {

// Vulkan with a second graphics queue. Creates the queue at the first call. State().mutex held, as in the others.
bool AvailableLocked(VideoState &s);

// The swapchain images for this mode: the one shown, the game's one waiting its turn and the new frame's two, plus
// one.
inline constexpr uint32_t kImages = 5;
// Asks the swapchain for 'count' images; true when it has to be rebuilt for that.
bool SetImageCountLocked(VideoState &s, uint32_t count);

// A swapchain image without keeping the thread from presenting. False: the swapchain has to be rebuilt.
bool AcquireLocked(VideoState &s, plume::RenderCommandSemaphore *signal, uint32_t *index);

// After the submission that drew both: the order and the pacing are up to the thread.
void QueuePairLocked(VideoState &s, uint32_t generated, uint32_t real);

// Measurement (DESANVK_FG_MEASURE=1): when the GPU finishes what was just submitted, on the path without the thread.
void MeasureLocked(VideoState &s, bool generated);

// Waits for everything the thread holds to reach the screen: before rebuilding the swapchain or presenting outside it.
void Drain();
// Waits for the queues to finish, presents included (a frame's fence only covers the drawing): before destroying the
// swapchain and its semaphores. After Drain or Stop.
void WaitQueuesLocked(VideoState &s);
void Stop();

} // namespace renut::gpu::paced
