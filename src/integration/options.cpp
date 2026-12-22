#include "integration/options.h"

#include <fstream>
#include <mutex>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(renut_monitor, false, "NBA",
                    "Performance monitor: renderer, fps, frame time, upscaler, antialiasing and frame generation");

namespace desanvk::options {

// The renderer reads these options (std::string) on the render thread every frame; the menu runs on the interface
// thread. So the menu only queues them, and the render thread applies them at the start of the frame
// (ApplyPendingOptionsLocked); the menu's reads and the application share one mutex. Before the renderer draws (Load,
// at startup) they take effect at once.
namespace {
std::mutex g_mutex;
std::vector<std::pair<std::string, std::string>> g_pending;
bool g_drawing = false;

std::string ReadRegistry(std::string_view name) {
  auto it = rex::cvar::Registry().find(name);
  return it != rex::cvar::Registry().end() ? it->second.getter() : std::string();
}
bool WriteRegistry(std::string_view name, std::string_view value) {
  auto it = rex::cvar::Registry().find(name);
  return it != rex::cvar::Registry().end() && it->second.setter(value);
}
}  // namespace

std::string Get(std::string_view name) {
  std::lock_guard lock(g_mutex);
  for (auto it = g_pending.rbegin(); it != g_pending.rend(); ++it)
    if (it->first == name) return it->second;
  return ReadRegistry(name);
}

bool Set(std::string_view name, std::string_view value) {
  std::lock_guard lock(g_mutex);
  if (rex::cvar::Registry().find(name) == rex::cvar::Registry().end()) return false;
  if (!g_drawing) return WriteRegistry(name, value);
  g_pending.emplace_back(std::string(name), std::string(value));
  return true;
}

std::filesystem::path FileFor(const std::filesystem::path& config_toml) {
  return config_toml.parent_path() / "desanvk.ini";
}

void Load(const std::filesystem::path& file) {
  std::ifstream in(file);
  if (!in) return;
  std::string line;
  int applied = 0;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const auto eq = line.find('=');
    if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
    if (Set(std::string_view(line).substr(0, eq), std::string_view(line).substr(eq + 1))) ++applied;
  }
  REXLOG_INFO("DesanVK options: {} values from {}", applied, file.string());
}

bool Save(const std::filesystem::path& file, std::initializer_list<std::string_view> names) {
  const std::filesystem::path temp = file.string() + ".tmp";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << "# DesanVK options\n";
    for (std::string_view name : names) out << name << '=' << Get(name) << '\n';
    if (!out) return false;
  }
  std::error_code ec;
  std::filesystem::rename(temp, file, ec);
  return !ec;
}

}  // namespace desanvk::options

namespace renut::gpu {
void ApplyPendingOptionsLocked() {
  std::lock_guard lock(desanvk::options::g_mutex);
  desanvk::options::g_drawing = true;
  for (const auto& [name, value] : desanvk::options::g_pending)
    if (!desanvk::options::WriteRegistry(name, value)) REXLOG_WARN("DesanVK options: {} = {} refused", name, value);
  desanvk::options::g_pending.clear();
}
}  // namespace renut::gpu
