/**
 * @file    gpu/render/upscale.h
 * @brief   NBA: the main 3D view drawn at a lower scale and brought to the render resolution at its resolve, by a
 *          temporal upscaler (FSR 3.1, DLSS, XeSS) or, to test the path, a bilinear stretch.
 *
 * The main view is the game's multisampled full-size target (NBA Street: 1280x720 at 4x MSAA, resolved in four
 * tiles into the texture the post-processing reads; the HUD is composed into another target). With an upscaler on:
 *   - the view's targets get the input scale and one sample (the upscaler's antialiasing replaces MSAA);
 *   - its colour resolve writes the whole view, upscaled, into a destination of the render resolution's scale, once
 *     a frame (the other tiles' resolves are in it already); the post-processing and the HUD stay at that scale.
 */
#pragma once

#include <cstdint>

#include "renut_engine/gpu/d3d/d3d.h"
#include "renut_engine/gpu/render/render_scale.h"

namespace plume {
struct RenderTexture;
}

namespace renut::gpu {

struct HostSurface;
struct HostTexture;

// kFxaa / kSmaa: no upscaler, the view at the output scale with one sample and its resolve through the FXAA pass
// or SMAA (thirdparty/SMAA-ACE).
enum class UpscalerKind : uint32_t { kOff, kBilinear, kFsr, kDlss, kXess, kFsr4, kFxaa, kSmaa };

// At each frame start with the resolution (renut_upscaler, renut_upscale_quality, renut_antialiasing): when any of
// them or the output scale changed, the view's scale and samples change with them, and the targets are rebuilt at the
// next bind (the surface epoch moves, their keys differ).
void LatchUpscaleOptionsLocked(RenderScale output);
// The main view's host sample count with no upscaler (renut_antialiasing: off 1, msaa2 2, msaa8 8), 0 for the game's.
uint32_t MainViewSamplesOverride();
// What of the options a target of `desc` depends on, for its key: only the main view's (multisampled) targets.
uint64_t MainViewKeyBits(const d3d::SurfaceDesc &desc);
UpscalerKind ActiveUpscaler();
// NBA (performance monitor): what really ran (a temporal one without its SDK falls back to FSR) and the output scale.
UpscalerKind UpscalerRanLastFrame();
// renut_upscale_aa with a temporal upscaler on (and the pass built): FXAA or SMAA over its output.
enum class PostAa : uint32_t;
PostAa UpscalePostAa();
// SMAA was built and its pipelines made (draw.cpp).
bool SmaaAvailable();
RenderScale UpscaleOutputScale();
// NBA: the framebuffer kept by the per-object vectors (DrawObjectMotionLocked) holds the main view's depth texture and
// the vectors'. Whoever retires one of them calls this first, in the same frame: the framebuffer goes to the same
// queue and DrainSlot destroys it before the textures (nullptr: let it go in any case).
void ForgetObjectMotionTargetLocked(const plume::RenderTexture *texture);
// The surface is about to be retired or erased: if it is the main view's noted depth, it stops being it (the view's
// next resolve would read it already freed if no draw had noted it again before, as at a scene change).
void ForgetMainDepthLocked(const HostSurface *surface);
// The scale the main view is drawn at; the output's when no upscaler is on.
RenderScale UpscaleInputScale();

// Whether a target is the main 3D view (its scale and sample count follow the upscaler).
bool IsUpscaledView(const d3d::SurfaceDesc &desc);

// The colour resolve of an upscaled view into the texture at `dest_va`: true when handled (written now, or already
// this frame), false to resolve as usual.
bool UpscaleResolveLocked(HostSurface *surface, uint32_t dest_va, const d3d::TextureFetchConstant *dest_format);

// This frame's sub-pixel shift of the main view, in its host pixels (-0.5 to 0.5, x right, y down): Halton (2, 3) over
// the phases the providers ask for (8 x the area ratio, 8 at least). 0 for the bilinear test and when off.
float UpscaleJitterX();
float UpscaleJitterY();
uint32_t UpscaleFrameIndex();
// A temporal upscaler on: the main view's player draws are noted for the per-object vectors.
bool UpscaleWantsObjectMotion();
// The register of the shader's kBallMatrix (-1: none), from the constant table like kViewProjMatrix's.
int BallMatrixRegister(uint64_t hash);

// Frame end: the next frame's resolve writes again.
void UpscaleFrameEndLocked();

// The camera (motion vectors). The game's vertex shaders name their constants: the main view's camera is
// kViewProjMatrix, four rows (clip = x row0 + y row1 + z row2 + row3), at a register that depends on the shader (c0,
// c4, c240, c244). Read from each shader container's constant table when it is created (any thread); -1 when the
// shader has none.
void NoteShaderConstantTable(uint64_t hash, const uint8_t *container, uint32_t container_size);
int ViewProjRegister(uint64_t hash);
// A main-view draw's camera, rows of 4 floats (native order); the frame's camera is the one most of its draws use.
void NoteViewProjLocked(const float rows[16]);
// This frame's camera (its draws so far) and the previous frame's: false until both are known.
bool UpscaleCamera(float current[16], float previous[16]);
// The depth target of the main view's draws this frame, and their viewport's depth range: the stored depth is
// min_z + (max_z - min_z) * z/w (the NBA's runs from 1 at the near plane to 0).
void NoteMainDepthLocked(HostSurface *depth, float min_z, float max_z);
// The motion vectors' bindless slot after this frame's resolve (RG16F, UV, previous - current), or ~0u.
uint32_t UpscaleMotionSlot();

} // namespace renut::gpu
