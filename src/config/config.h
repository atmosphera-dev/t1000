// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CONFIG_CONFIG_H_
#define T1000_CONFIG_CONFIG_H_

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "api/options.h"
#include "certificates/rules.h"
#include "engine/ad_lists.h"
#include "engine/cards.h"
#include "input/pointer.h"
#include "plugins/host.h"

namespace t1000 {

// The MCP plugin that comes with T1000.
struct McpConfig {
  std::optional<bool> enabled;     // Nothing: if this T1000 was built with it.
  Json settings = Json::object();  // What the plugin gets.
};

// The recorder that comes with T1000.
struct RecorderConfig {
  std::optional<bool> enabled;     // As above.
  Json settings = Json::object();  // The same.
};

struct Config {
  std::chrono::minutes idle_timeout{480};  // Zero: never.
  uint64_t max_sessions = 0;               // Zero: no limit.
  PointerStyle pointer = PointerStyle::kDirect;
  AdListsConfig ad_lists;
  CardsConfig cards;
  McpConfig mcp;
  RecorderConfig recorder;
  ApiOptions api;
  std::vector<PluginFile> plugins;
  std::vector<CertificateRule> certificates = DefaultCertificateRules();
};

struct ConfigResult {
  Config config;
  std::string error;  // Names the key, or the place in the file. Empty if fine.
};

// |text| is a JSON object, with // and /* */ comments. Relative paths start at
// |directory|, which must be absolute.
ConfigResult ParseConfig(std::string_view text,
                         const std::filesystem::path& directory);

// The file must exist. Its errors also name the file.
ConfigResult ReadConfig(const std::filesystem::path& file);

// $XDG_CONFIG_HOME/t1000/config.json, or the same in $HOME/.config. The
// parameters are the two variables, null if not set. Nothing if neither has an
// absolute path.
std::optional<std::filesystem::path> DefaultConfigFile(const char* config_home,
                                                       const char* home);

}  // namespace t1000

#endif  // T1000_CONFIG_CONFIG_H_
