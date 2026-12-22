// Compatibility: Renut uses {fmt}; 0.13 uses std::format, with the same syntax.
#pragma once
#include <format>
#include <iterator>
#include <string>
namespace fmt {
using std::format;
using std::format_to;
using std::format_to_n;
using std::formatted_size;
using std::vformat;
using std::make_format_args;
using std::format_string;
template <typename... T>
inline std::string to_string(T&&... v) { return std::to_string(std::forward<T>(v)...); }
template <typename T>
inline const void* ptr(T* p) { return p; }
}  // namespace fmt
