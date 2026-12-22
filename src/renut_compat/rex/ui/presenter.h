#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
namespace rex::ui {
class Presenter;
struct RawImage {
  uint32_t width = 0;
  uint32_t height = 0;
  size_t stride = 0;
  std::vector<uint8_t> data;  // R8 G8 B8 X8
};
}  // namespace rex::ui
