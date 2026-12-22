// Compatibility: the older rexglue called a hook before each controller read (latency measurement). No effect here.
#pragma once
#include <functional>
namespace rex::input { inline void SetReadHook(std::function<void()>) {} }
