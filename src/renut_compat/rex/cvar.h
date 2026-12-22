// Compatibility: the older rexglue's cvars (REXCVAR_*) over a simple registry. 0.13 has rex::Setting, of another
// shape; Renut only needs values with a default, read by REXCVAR_GET and changed by name. Values: DESANVK_<name>=value
// in the environment (or the old name, NBA_RENUT_<name>), or rex::cvar::SetFlagByName (e.g. --name=value arguments).
#pragma once

#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace rex::cvar {
// Inline namespace: another module of the same executable may bring its own rex::cvar::FlagEntry and GetFlagByName.
// With the same name the linker kept only one destructor (the other module's) and destroyed this map with it: a crash
// at process exit. In here the symbols get names of their own; the code does not change.
inline namespace renut {

enum class Lifecycle { kInitOnly, kHotReload, kRequiresRestart };

struct FlagEntry {
  std::function<bool(std::string_view)> setter;
  std::function<std::string()> getter;
};

inline std::map<std::string, FlagEntry, std::less<>>& Registry() {
  static std::map<std::string, FlagEntry, std::less<>> r;
  return r;
}

inline bool SetFlagByName(std::string_view name, std::string_view value) {
  auto it = Registry().find(name);
  return it != Registry().end() && it->second.setter(value);
}

inline std::string GetFlagByName(std::string_view name) {
  auto it = Registry().find(name);
  return it != Registry().end() ? it->second.getter() : std::string();
}

// --name=value from the process arguments.
inline void ApplyArgs(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    std::string_view a = argv[i];
    if (a.rfind("--", 0) != 0) continue;
    a.remove_prefix(2);
    const auto eq = a.find('=');
    if (eq == std::string_view::npos) SetFlagByName(a, "true");
    else SetFlagByName(a.substr(0, eq), a.substr(eq + 1));
  }
}

inline bool ParseBool(std::string_view v) {
  return v == "1" || v == "true" || v == "TRUE" || v == "True" || v == "yes" || v == "on";
}

class FlagRegistrar {
 public:
  FlagRegistrar(const char* name, FlagEntry entry) {
    const std::string env = std::string("DESANVK_") + name, old_name = std::string("NBA_RENUT_") + name;
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
    const char* v = std::getenv(env.c_str());
    if (!v) v = std::getenv(old_name.c_str());
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
    if (v) entry.setter(v);
    Registry()[name] = std::move(entry);
  }
  FlagRegistrar&& lifecycle(Lifecycle) && { return std::move(*this); }
  FlagRegistrar&& range(double, double) && { return std::move(*this); }
  FlagRegistrar&& allowed(std::initializer_list<std::string>) && { return std::move(*this); }
  FlagRegistrar&& debug_only() && { return std::move(*this); }
  FlagRegistrar&& validator(std::function<bool(std::string_view)>) && { return std::move(*this); }
  FlagRegistrar(FlagRegistrar&&) = default;
};

}  // namespace renut
}  // namespace rex::cvar

#define REXCVAR_DECLARE(type, name) type& FLAGS_##name##_storage_()
#define REXCVAR_GET(name) (FLAGS_##name##_storage_())
#define REXCVAR_SET(name, value) (FLAGS_##name##_storage_() = (value))

#define REXCVAR_DETAIL_DEFINE(type, name, default_val, parse, print)                      \
  type& FLAGS_##name##_storage_() {                                                     \
    static type storage = (default_val);                                                \
    return storage;                                                                     \
  }                                                                                     \
  [[maybe_unused]] static auto _cvar_reg_##name = ::rex::cvar::FlagRegistrar(          \
      #name, ::rex::cvar::FlagEntry{[](std::string_view v) {                            \
                                      FLAGS_##name##_storage_() = parse;                \
                                      return true;                                      \
                                    },                                                  \
                                    []() -> std::string { return print; }})

#define REXCVAR_DEFINE_BOOL(name, default_val, category, desc) \
  REXCVAR_DETAIL_DEFINE(bool, name, default_val, ::rex::cvar::ParseBool(v),         \
                        FLAGS_##name##_storage_() ? "true" : "false")
#define REXCVAR_DEFINE_INT32(name, default_val, category, desc)                                 \
  REXCVAR_DETAIL_DEFINE(int32_t, name, default_val, (int32_t)std::strtol(std::string(v).c_str(), nullptr, 0), \
                        std::to_string(FLAGS_##name##_storage_()))
#define REXCVAR_DEFINE_UINT32(name, default_val, category, desc)                                 \
  REXCVAR_DETAIL_DEFINE(uint32_t, name, default_val, (uint32_t)std::strtoul(std::string(v).c_str(), nullptr, 0), \
                        std::to_string(FLAGS_##name##_storage_()))
#define REXCVAR_DEFINE_INT64(name, default_val, category, desc)                                 \
  REXCVAR_DETAIL_DEFINE(int64_t, name, default_val, (int64_t)std::strtoll(std::string(v).c_str(), nullptr, 0), \
                        std::to_string(FLAGS_##name##_storage_()))
#define REXCVAR_DEFINE_UINT64(name, default_val, category, desc)                                 \
  REXCVAR_DETAIL_DEFINE(uint64_t, name, default_val, (uint64_t)std::strtoull(std::string(v).c_str(), nullptr, 0), \
                        std::to_string(FLAGS_##name##_storage_()))
#define REXCVAR_DEFINE_DOUBLE(name, default_val, category, desc)                          \
  REXCVAR_DETAIL_DEFINE(double, name, default_val, std::strtod(std::string(v).c_str(), nullptr), \
                        std::to_string(FLAGS_##name##_storage_()))
#define REXCVAR_DEFINE_STRING(name, default_val, category, desc) \
  REXCVAR_DETAIL_DEFINE(std::string, name, default_val, std::string(v), FLAGS_##name##_storage_())
