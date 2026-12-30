// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "config/config.h"

#include <algorithm>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <utility>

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

bool ReadSwitch(const Json& json, const std::string& key) {
  if (!json.is_boolean()) {
    throw ConfigError(key + " must be true or false");
  }
  return json;
}

void ReadInput(const Json& json, Config& config) {
  RequireObject(json, "input");
  RequireKnownKeys(json, "input.", {"pointer"});
  if (json.contains("pointer")) {
    const auto style =
        json["pointer"].is_string()
            ? FindPointerStyle(json["pointer"].get<std::string>())
            : std::nullopt;
    if (!style) {
      throw ConfigError("input.pointer must be \"direct\" or \"natural\"");
    }
    config.pointer = *style;
  }
}

void ReadAdBlocking(const Json& json,
                    const std::filesystem::path& directory,
                    Config& config) {
  RequireObject(json, "adblock");
  RequireKnownKeys(json, "adblock.", {"enabled", "lists"});
  if (json.contains("enabled")) {
    config.ad_lists.enabled = ReadSwitch(json["enabled"], "adblock.enabled");
  }
  if (json.contains("lists")) {
    RequireText(json["lists"], "adblock.lists");
    config.ad_lists.lists = directory / json["lists"].get<std::string>();
  }
}

void ReadGraphics(const Json& json, Config& config) {
  RequireObject(json, "graphics");
  RequireKnownKeys(json, "graphics.", {"card"});
  if (!json.contains("card")) {
    return;
  }
  const std::string card =
      json["card"].is_string() ? json["card"].get<std::string>() : "";
  if (card.starts_with("/")) {
    config.cards.node = card;
  } else if (card != "auto" && card != "none") {
    throw ConfigError(
        "graphics.card must be \"auto\", \"none\" or the path of a render "
        "node, like \"/dev/dri/renderD128\"");
  }
  config.cards.enabled = card != "none";
}

// What the MCP server and the WebSocket both have. |prefix| is where |json| is,
// like "mcp.".
void RequireNetworkSettings(const Json& json, const std::string& prefix) {
  RequireKnownKeys(
      json, prefix,
      {"enabled", "listen", "port", "token_file", "hosts", "origins"});
  for (const char* text : {"listen", "token_file"}) {
    if (json.contains(text)) {
      RequireText(json[text], prefix + text);
    }
  }
  if (json.contains("port")) {
    ReadCount(json["port"], prefix + "port", UINT16_MAX);
  }
  for (const char* list : {"hosts", "origins"}) {
    if (json.contains(list)) {
      RequireTexts(json[list], prefix + list);
    }
  }
}

McpConfig ReadMcp(const Json& json, const std::filesystem::path& directory) {
  RequireObject(json, "mcp");
  RequireNetworkSettings(json, "mcp.");
  McpConfig mcp;
  mcp.settings = json;
  mcp.settings.erase("enabled");
  if (json.contains("enabled")) {
    mcp.enabled = ReadSwitch(json["enabled"], "mcp.enabled");
  }
  if (json.contains("token_file")) {
    mcp.settings["token_file"] =
        directory / json["token_file"].get<std::string>();
  }
  return mcp;
}

RecorderConfig ReadRecorder(const Json& json,
                            const std::filesystem::path& directory) {
  RequireObject(json, "recorder");
  RequireKnownKeys(json, "recorder.", {"enabled", "folder"});
  RecorderConfig recorder;
  if (json.contains("enabled")) {
    recorder.enabled = ReadSwitch(json["enabled"], "recorder.enabled");
  }
  if (json.contains("folder")) {
    RequireText(json["folder"], "recorder.folder");
    recorder.settings["folder"] = directory / json["folder"].get<std::string>();
  }
  return recorder;
}

// Nothing if it is not turned on. Its settings must be right all the same.
std::optional<WebSocketOptions> ReadWebSocket(
    const Json& json,
    const std::filesystem::path& directory) {
  RequireObject(json, "api.websocket");
  RequireNetworkSettings(json, "api.websocket.");
  if (!json.contains("enabled") ||
      !ReadSwitch(json["enabled"], "api.websocket.enabled")) {
    return std::nullopt;
  }
  WebSocketOptions websocket;
  websocket.listen = json.value("listen", websocket.listen);
  websocket.port = json.value("port", websocket.port);
  if (json.contains("token_file")) {
    websocket.token_file = directory / json["token_file"].get<std::string>();
  }
  websocket.hosts = json.value("hosts", websocket.hosts);
  websocket.origins = json.value("origins", websocket.origins);
  return websocket;
}

ApiOptions ReadApi(const Json& json, const std::filesystem::path& directory) {
  RequireObject(json, "api");
  RequireKnownKeys(json, "api.", {"socket", "websocket"});
  ApiOptions api;
  if (json.contains("socket")) {
    const Json& socket = json["socket"];
    RequireObject(socket, "api.socket");
    RequireKnownKeys(socket, "api.socket.", {"enabled"});
    if (socket.contains("enabled")) {
      api.socket = ReadSwitch(socket["enabled"], "api.socket.enabled");
    }
  }
  if (json.contains("websocket")) {
    api.websocket = ReadWebSocket(json["websocket"], directory);
  }
  return api;
}

AddressScope ReadAddressScope(const Json& json, const std::string& key) {
  for (const auto& [name, scope] :
       {std::pair("this-machine", AddressScope::kThisMachine),
        std::pair("local-network", AddressScope::kLocalNetwork),
        std::pair("any", AddressScope::kAny)}) {
    if (json == name) {
      return scope;
    }
  }
  throw ConfigError(key +
                    " must be \"this-machine\", \"local-network\" or \"any\"");
}

CertificateRule ReadCertificateRule(const Json& json, const std::string& key) {
  RequireObject(json, key);
  RequireKnownKeys(json, key + ".", {"name", "addresses", "fingerprint"});
  CertificateRule rule;
  RequireText(json.value("name", Json()), key + ".name");
  const auto name = NormalRuleName(json["name"].get<std::string>());
  if (!name) {
    throw ConfigError(key +
                      ".name must be the name of a host, or \"*.\" and the end "
                      "of one, like \"*.home\". Write other alphabets as "
                      "\"xn--\"");
  }
  rule.name = *name;
  rule.addresses =
      ReadAddressScope(json.value("addresses", Json()), key + ".addresses");
  if (json.contains("fingerprint")) {
    RequireText(json["fingerprint"], key + ".fingerprint");
    const auto fingerprint =
        NormalFingerprint(json["fingerprint"].get<std::string>());
    if (!fingerprint) {
      throw ConfigError(key +
                        ".fingerprint must be the SHA-256 of a certificate, "
                        "64 hexadecimal digits");
    }
    rule.fingerprint = *fingerprint;
  }
  return rule;
}

std::vector<CertificateRule> ReadCertificates(const Json& json) {
  RequireObject(json, "certificates");
  RequireKnownKeys(json, "certificates.", {"defaults", "accept"});
  std::vector<CertificateRule> rules;
  if (!json.contains("defaults") ||
      ReadSwitch(json["defaults"], "certificates.defaults")) {
    rules = DefaultCertificateRules();
  }
  const Json accept = json.value("accept", Json::array());
  if (!accept.is_array()) {
    throw ConfigError("certificates.accept must be a list");
  }
  for (size_t i = 0; i < accept.size(); ++i) {
    rules.push_back(ReadCertificateRule(
        accept[i], "certificates.accept[" + std::to_string(i) + "]"));
  }
  return rules;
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
  RequireKnownKeys(json, "",
                   {"sessions", "input", "adblock", "graphics", "mcp", "api",
                    "recorder", "certificates", "plugins"});
  Config config;
  if (json.contains("sessions")) {
    ReadSessions(json["sessions"], config);
  }
  if (json.contains("input")) {
    ReadInput(json["input"], config);
  }
  if (json.contains("adblock")) {
    ReadAdBlocking(json["adblock"], directory, config);
  }
  if (json.contains("graphics")) {
    ReadGraphics(json["graphics"], config);
  }
  if (json.contains("mcp")) {
    config.mcp = ReadMcp(json["mcp"], directory);
  }
  if (json.contains("recorder")) {
    config.recorder = ReadRecorder(json["recorder"], directory);
  }
  if (json.contains("api")) {
    config.api = ReadApi(json["api"], directory);
  }
  if (json.contains("certificates")) {
    config.certificates = ReadCertificates(json["certificates"]);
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
