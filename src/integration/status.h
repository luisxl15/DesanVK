// The renderer's status, for a performance monitor, without including the engine.
#pragma once

#include <cstdint>

namespace desanvk {

struct Status {
  bool native = false;        // DesanVK is drawing (else, the SDK's emulated GPU)
  bool vulkan = false;        // the backend in use
  double fps = 0.0;           // the game's frames per second (from the SDK, in both modes)
  double frame_ms = 0.0;      // mean of the last second
  uint64_t frames = 0;        // the game's frames since the start
  const char* upscaler = "";  // what really ran: off, bilinear, fsr, fsr4, dlss, xess, fxaa, smaa
  float input_scale = 1.0f;   // scale of the drawn resolution over 720p
  float output_scale = 1.0f;  // scale of the delivered image (after the upscaler)
  float widening = 1.0f;      // image width over the 16:9 one (ultrawide)
  uint32_t samples = 0;       // MSAA forced on the main view (0: the game's)
  const char* upscaler_aa = "";  // over the temporal upscaler's output (renut_upscale_aa): "", "fxaa" or "smaa"
  bool smaa = false;             // SMAA was compiled and its pipelines created
  uint64_t generated = 0;     // generated frames since the start (frame generation)
};

// From any thread; loosely read values (to show, not to decide on).
Status ReadStatus();

}  // namespace desanvk
