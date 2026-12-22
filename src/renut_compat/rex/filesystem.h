#pragma once
#include <filesystem>
#include <rex/platform/file.h>
#if defined(__ANDROID__)
#include <cstdlib>
namespace rex::filesystem {
// On Android the executable is /system/bin/app_process64: the caches go to the game's folder.
inline std::filesystem::path GetExecutableFolder() {
  const char* base = std::getenv("XDG_CONFIG_HOME");
  return base && *base ? std::filesystem::path(base) / "nbastreet" : ::rex::platform::GetExecutableFolder();
}
}  // namespace rex::filesystem
#else
namespace rex::filesystem { using ::rex::platform::GetExecutableFolder; }
#endif
