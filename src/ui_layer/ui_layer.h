// The interface layer over the game (SDK 0.13's ImGui, drawn by Renut): textures for whoever draws in it. The
// ImTextureID of a texture from here is its pointer.
#pragma once
#include <cstdint>
#include <memory>

namespace rex::ui {

// The older rexglue API's name, which callers may declare ahead.
class ImmediateTexture {
 public:
  ImmediateTexture(uint32_t width, uint32_t height) : width_(width), height_(height) {}
  virtual ~ImmediateTexture() = default;
  uint32_t width() const { return width_; }
  uint32_t height() const { return height_; }

 private:
  uint32_t width_;
  uint32_t height_;
};

}  // namespace rex::ui

namespace desanvk::ui {

using Texture = rex::ui::ImmediateTexture;

// RGBA8, from any thread; the GPU receives the pixels at the first frame that draws it. Null without Renut.
std::unique_ptr<Texture> CreateTexture(uint32_t width, uint32_t height, bool linear, const uint8_t* rgba);

// Turns the layer on (once, after Renut created the device).
void StartLayer();
void StopLayer();

}  // namespace desanvk::ui
