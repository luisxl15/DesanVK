// Compatibility: log categories by name (older rexglue) over 0.13's static categories.
#pragma once
#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>
namespace rex {
using LogCategoryId = ::rex::log::LogCategory&;
inline ::rex::log::LogCategory& RegisterLogCategory(const char* name) {
  return *new ::rex::log::LogCategory{name, name};
}
}  // namespace rex
