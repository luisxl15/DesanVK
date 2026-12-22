/**
 * @file    gpu/render/frame_gen.h
 * @brief   NBA: frame generation (renut_frame_generation = fsr | dlss): one frame between each two the game presents,
 *          interpolated by AMD FSR 3.1 or NVIDIA DLSS-G from the presented frames and the main view's depth and motion
 *          vectors, and presented by Renut before the real one, half a frame earlier.
 *
 * It needs the main view's motion vectors, so a temporal upscaler (renut_upscaler fsr, xess or dlss). The generated
 * frame is the whole guest frame (HUD included), at its size; the scan-out then scales it as the real one. DLSS-G
 * needs an RTX 40 or later; without it FSR is used. Two presents a game frame: with vsync on, the display has to run
 * at twice the game's rate (120 Hz for 60 fps), else the presents wait on it.
 */
#pragma once

#include "renut_engine/gpu/render/upscale_provider.h"

namespace renut::gpu {

struct PresentImage;

bool FrameGenEnabled();
// NBA (performance monitor): frames generated since the start.
uint64_t FrameGenGeneratedTotal();

// At the main view's resolve: this frame's depth, vectors, render size, jitter, camera and clip_to_prev (the rest of
// the frame is filled at the present).
void FrameGenNoteInputsLocked(const FrameGenFrame &inputs);

// The vectors' and depth's textures are about to go (another size): nothing of the generation may name them after.
void FrameGenForgetInputsLocked();

// At the game's present, the command list open: records the frame between the last presented and `image` and gives
// it as `generated`. False when there is none this time (off, no inputs this frame, the first frame, unavailable).
// hudless: the frame before its HUD reduced as `image` was (present.cpp); null: the copy as it was taken.
bool FrameGenRecordLocked(const PresentImage &image, PresentImage *generated, const PresentImage *hudless = nullptr);
// A frame would be generated at this present (on, and the main view's inputs noted).
bool FrameGenPendingLocked();
// This frame's copy before the HUD, when it was taken and is of `image`'s size, as something to scan out.
bool FrameGenHudlessImageLocked(const PresentImage &image, PresentImage *out);

// After the generated frame's present: waits until half the game's frame interval has passed since it.
void FrameGenPaceLocked();

// The frame before its HUD. The surface the game resolves last before a present is the presented one; in the next
// frame, after the main view's resolve, the first draw into it that is not a rectangle list (its composite of the
// main view and the post-processing is one) is the HUD's first: the surface is copied there (FrameGenHudlessLocked
// gives the copy's texture, and the caller copies into it and leaves it in SHADER_READ).
void FrameGenNoteResolveLocked(uint32_t surface_va);
bool FrameGenWantsHudlessLocked(uint32_t surface_va, uint32_t primitive);
plume::RenderTexture *FrameGenHudlessLocked(uint32_t w, uint32_t h, uint32_t format);

} // namespace renut::gpu
