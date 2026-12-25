// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "config/config.h"

#include <algorithm>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <sstream>
#include <stdexcept>

#include "commands/json.h"

namespace t1000 {
namespace {

// A hundred years. Much more would not fit into the clock's numbers.
constexpr uint64_t kMaxIdleMinutes = 100ull * 365 * 24 * 60;

// Only thrown and caught in this file.
struct ConfigError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

void RequireObject(const Json& json, const std::string& what) {
  if (!json.is_object()) {
    throw ConfigError(what + " must be an object");
  }
}

// |prefix| is where |object| is, like "sessions.".
void RequireKnownKeys(const Json& object,
                      const std::string& prefix,
                      std::initializer_list<std::string_view> known) {
  for (const auto& [key, value] : object.items()) {
    if (std::find(known.begin(), known.end(), key) == known.end()) {
      throw ConfigError("unknown key \"" + prefix + key + "\"");
    }
  }
}

uint64_t ReadCount(const Json& json, const std::string& key, uint64_t max) {
  if (!json.is_number_unsigned() || json.get<uint64_t>() > max) {
    throw ConfigError(key + " must be a whole number from 0 to " +
                      std::to_string(max));
  }
  return json;
}

void ReadSessions(const Json& json, Config& config) {
  RequireObject(json, "sessions");
  RequireKnownKeys(json, "sessions.", {"idle_timeout_minutes", "max"});
  if (json.contains("idle_timeout_minutes")) {
    config.idle_timeout = std::chrono::minutes(
        ReadCount(json["idle_timeout_minutes"], "sessions.idle_timeout_minutes",
                  kMaxIdleMinutes));
  }
  if (json.contains("max")) {
    config.max_sessions = ReadCount(json["max"], "sessions.max", UINT32_MAX);
  }
}

void RequireText(const Json& json, const std::string& what) {
  if (!json.is_string() || json == "") {
    throw ConfigError(what + " must be a text that is not empty");
  }
}

void RequireTexts(const Json& json, const std::string& what) {
  if (!json.is_array()) {
    throw ConfigError(what + " must be a list");
  }
  for (size_t i = 0; i < json.size(); ++i) {
    RequireText(json[i], what + "[" + std::to_string(i) + "]");
  }
}

McpConfig ReadMcp(const Json& json, const std::filesystem::path& directory) {
  RequireObject(json, "mcp");
  RequireKnownKeys(
      json, "mcp.",
      {"enabled", "listen", "port", "token_file", "hosts", "origins"});
  McpConfig mcp;
  mcp.settings = json;
  mcp.settings.erase("enabled");
  if (json.contains("enabled")) {
    if (!json["enabled"].is_boolean()) {
      throw ConfigError("mcp.enabled must be true or false");
    }
    mcp.enabled = json["enabled"];
  }
  if (json.contains("listen")) {
    RequireText(json["listen"], "mcp.listen");
  }
  if (json.contains("port")) {
    ReadCount(json["port"], "mcp.port", UINT16_MAX);
  }
  if (json.contains("token_file")) {
    RequireText(json["token_file"], "mcp.token_file");
    mcp.settings["token_file"] =
        (directory / json["token_file"].get<std::string>()).lexically_normal();
  }
  for (const char* list : {"hosts", "origins"}) {
    if (json.contains(list)) {
      RequireTexts(json[list], std::string("mcp.") + list);
    }
  }
  return mcp;
}

PluginFile ReadPlugin(const Json& json,
                      const std::string& key,
                      const std::filesystem::path& directory) {
  RequireObject(json, key);
  RequireKnownKeys(json, key + ".", {"path", "config"});
  const Json path = json.value("path", Json());
  if (!path.is_string() || path == "") {
    throw ConfigError(key + ".path must be the plugin's file");
  }
  PluginFile plugin;
  // As it is: taking out ".." here would go wrong after a link.
  plugin.path = directory / path.get<std::string>();
  plugin.config = json.value("config", Json::object());
  RequireObject(plugin.config, key + ".config");
  return plugin;
}

Config ReadAll(const Json& json, const std::filesystem::path& directory) {
  RequireObject(json, "the configuration");
  RequireKnownKeys(json, "", {"sessions", "mcp", "plugins"});
  Config config;
  if (json.contains("sessions")) {
    ReadSessions(json["sessions"], config);
  }
  if (json.contains("mcp")) {
    config.mcp = ReadMcp(json["mcp"], directory);
  }
  const Json plugins = json.value("plugins", Json::array());
  if (!plugins.is_array()) {
    throw ConfigError("plugins must be a list");
  }
  for (const Json& plugin : plugins) {
    config.plugins.push_back(ReadPlugin(
        plugin, "plugins[" + std::to_string(config.plugins.size()) + "]",
        directory));
  }
  return config;
}

ConfigResult Problem(const std::string& error) {
  ConfigResult result;
  result.error = error;
  return result;
}

}  // namespace

ConfigResult ParseConfig(std::string_view text,
                         const std::filesystem::path& directory) {
  // The parser would take one for the end of the text.
  if (text.find('\0') != std::string_view::npos) {
    return Problem("there is a NUL byte in it");
  }
  try {
    ConfigResult result;
    result.config = ReadAll(Json::parse(text, nullptr, true, true), directory);
    return result;
  } catch (const Json::parse_error& error) {
    return Problem(error.what());  // Has the line and the column.
  } catch (const Json::out_of_range& error) {
    return Problem(error.what());  // Names a number that is too big.
  } catch (const ConfigError& error) {
    return Problem(error.what());
  }
}

ConfigResult ReadConfig(const std::filesystem::path& file) {
  std::error_code error;
  const std::filesystem::path path = std::filesystem::absolute(file, error);
  std::ifstream stream(path);
  std::ostringstream text;
  // Reading a directory only fails here, and an empty file adds nothing.
  if (error || !stream || stream.peek() == EOF || !(text << stream.rdbuf())) {
    return Problem("cannot read " + file.string() + ", or it is empty");
  }
  ConfigResult result = ParseConfig(text.str(), path.parent_path());
  if (!result.error.empty()) {
    result.error = file.string() + ": " + result.error;
  }
  return result;
}

std::optional<std::filesystem::path> DefaultConfigFile(const char* config_home,
                                                       const char* home) {
  const auto is_absolute = [](const char* path) {
    return path && std::filesystem::path(path).is_absolute();
  };
  const std::filesystem::path file = "t1000/config.json";
  if (is_absolute(config_home)) {
    return config_home / file;
  }
  if (is_absolute(home)) {
    return std::filesystem::path(home) / ".config" / file;
  }
  return std::nullopt;
}

}  // namespace t1000
