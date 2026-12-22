// The renderer's options by name, for code that does not include its cvar registry (a menu), and the file that keeps
// them between runs (name=value lines). The SDK's registry does not see them, so its TOML does not store them.
#pragma once

#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>

namespace desanvk::options {

std::string Get(std::string_view name);
bool Set(std::string_view name, std::string_view value);

// The file sits next to the configuration TOML. Load overrides the environment (DESANVK_*): it is the choice made in
// the menu. Without a file, nothing changes.
std::filesystem::path FileFor(const std::filesystem::path& config_toml);
void Load(const std::filesystem::path& file);
bool Save(const std::filesystem::path& file, std::initializer_list<std::string_view> names);

}  // namespace desanvk::options
