/**
 * @file    gpu/backend/video_internal.h
 * @brief   Frame-ring helpers shared by video.cpp and present.cpp.
 *          All require State().mutex to be held.
 */
#pragma once

#include <string>

#include "renut_engine/gpu/backend/video.h"

namespace renut::gpu::detail {

// The swapchain's format, and that of every pipeline that draws into it. Android surfaces offer RGBA order only.
#if defined(__ANDROID__)
inline constexpr plume::RenderFormat kSwapChainFormat = plume::RenderFormat::R8G8B8A8_UNORM;
#else
inline constexpr plume::RenderFormat kSwapChainFormat = plume::RenderFormat::B8G8R8A8_UNORM;
#endif

// (Re)builds swapchain framebuffers and per-image present semaphores.
bool BuildSwapChainTargets(VideoState &s);

// Frees everything retired into 'slot' and rewinds its upload ring. Only once
// the slot's fence has been waited.
void DrainSlot(VideoState &s, uint32_t slot);

// Waits every submitted slot's fence (resize / shutdown).
void WaitAllSubmitted(VideoState &s);

// Ends and submits the open list for the current slot, then moves to the next
// slot, waiting its fence and draining it.
void SubmitAndAdvance(VideoState &s, plume::RenderCommandSemaphore *wait,
                      plume::RenderCommandSemaphore *signal);

// Completes draw work recorded ahead of its data (draw.cpp) and closes any
// open render pass state before the list is ended.
void FinishRecordingLocked(VideoState &s);

// Submits the open list, waits for the GPU to finish it and opens a new list
// in the same slot: for results the CPU needs before recording goes on.
void SubmitAndWaitLocked(VideoState &s);

// NBA: the open list's prologue, begun on first use, for copies that must come before everything the list holds
// ('buffer' gets a COPY barrier at its first use and a GRAPHICS one when the prologue ends). Null when off
// (DESANVK_SEED_PROLOGUE=0) or not creatable.
plume::RenderCommandList *PrologueLocked(VideoState &s, plume::RenderBuffer *buffer);
// Ends the prologue of 'list', if open, and returns it (null otherwise): submit it right before 'list'.
const plume::RenderCommandList *EndPrologueLocked(VideoState &s, const plume::RenderCommandList *list);

// Waits for a slot's submitted list, if it has one (its fence is waited only
// once), ahead of the slot's reuse.
void WaitSlotLocked(VideoState &s, uint32_t slot);

// banjo-nx (2026-10-20, input latency, banjo_deko3d_latency_trim): after the frame's present, holds the render thread
// until the GPU has finished all but the frame's last part (video.cpp); its 10 s report line (empty when off).
void LatencyTrimLocked(VideoState &s);
std::string LatencyTrimReport();  // atomics: any thread

// Once a slot's lists have finished: writes the results of its memexport
// draws to guest memory (draw.cpp).
void CompleteMemExportsLocked(uint32_t slot);

// Once a slot's lists have finished: the cached vertex and index copies freed
// while it recorded can be reused (draw.cpp).
void ReleaseCacheCopiesLocked(uint32_t slot);

// A new descriptor set for stream_convert_cs (its buffers unset).
std::unique_ptr<plume::RenderDescriptorSet> CreateStreamConvertSet(VideoState &s);
// A new descriptor set for target_readback_cs's words buffer (unset).
std::unique_ptr<plume::RenderDescriptorSet> CreateTargetReadbackSet(VideoState &s);
// NBA: a new descriptor set for the SMAA passes (unset; null without NBA_SMAA_ACE).
std::unique_ptr<plume::RenderDescriptorSet> CreateSmaaSet(VideoState &s);
// Right after the current list begins / before it ends: its GPU timestamps.
void BeginListTiming(VideoState &s);
void EndListTiming(VideoState &s, bool last_in_frame);

} // namespace renut::gpu::detail
