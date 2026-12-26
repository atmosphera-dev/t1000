// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/emulation.h"

#include <regex>
#include <utility>
#include <vector>

#include "commands/json.h"
#include "devtools/network.h"

namespace t1000 {
namespace {

using Command = std::pair<std::string, Json>;  // Method and parameters.

Json MediaFeatures(const Emulation& wanted) {
  Json features = Json::array();
  if (wanted.color_scheme != Emulation::ColorScheme::kAsIs) {
    const bool is_dark = wanted.color_scheme == Emulation::ColorScheme::kDark;
    features.push_back({{"name", "prefers-color-scheme"},
                        {"value", is_dark ? "dark" : "light"}});
  }
  if (wanted.reduced_motion) {
    features.push_back(
        {{"name", "prefers-reduced-motion"}, {"value", "reduce"}});
  }
  return features;
}

Json NetworkConditions(Emulation::Network network) {
  Json conditions = {{"offline", network == Emulation::Network::kOffline},
                     {"latency", 0},
                     {"downloadThroughput", -1},
                     {"uploadThroughput", -1}};
  if (network == Emulation::Network::kSlow) {
    conditions["latency"] = 562.5;
    conditions["downloadThroughput"] = 180000;  // Bytes a second.
    conditions["uploadThroughput"] = 84375;
  }
  return conditions;
}

std::vector<Command> CommandsFor(const Emulation& wanted) {
  // An empty user agent stands for the real one.
  Json agent = {{"userAgent", ""}};
  if (!wanted.language.empty()) {
    agent["acceptLanguage"] = wanted.language;
  }
  Json touch = {{"enabled", wanted.touch}};
  if (wanted.touch) {
    touch["maxTouchPoints"] = 5;
  }
  std::vector<Command> commands = {
      {"Emulation.setUserAgentOverride", agent},
      {"Emulation.setEmulatedMedia", {{"features", MediaFeatures(wanted)}}},
      {"Emulation.setTouchEmulationEnabled", touch},
      {"Network.emulateNetworkConditions", NetworkConditions(wanted.network)},
  };
  if (wanted.network != Emulation::Network::kAsIs) {
    // Without this it is only for the page itself, not for what that loads.
    // Others may need it as well, so nobody turns it off.
    commands.insert(commands.begin(), {"Network.enable", NetworkBuffers()});
  }
  return commands;
}

}  // namespace

bool IsLanguage(const std::string& text) {
  static const std::regex kLanguage("[A-Za-z]{2,3}(-[A-Za-z0-9]{2,8}){0,3}");
  return std::regex_match(text, kLanguage);
}

void Emulate(const std::shared_ptr<ToolsChannel>& channel,
             const Emulation& wanted,
             std::function<void(EmulationProblem)> done) {
  struct Progress {
    size_t left;
    EmulationProblem problem = EmulationProblem::kNone;  // The first one.
    std::function<void(EmulationProblem)> done;
  };
  const std::vector<Command> commands = CommandsFor(wanted);
  const auto progress = std::make_shared<Progress>(
      Progress{commands.size(), EmulationProblem::kNone, std::move(done)});
  for (const auto& [method, parameters] : commands) {
    channel->Call(method, parameters, [progress](const ToolsAnswer& answer) {
      if (answer.state != ToolsAnswer::State::kDone &&
          progress->problem == EmulationProblem::kNone) {
        progress->problem = answer.state == ToolsAnswer::State::kRefused
                                ? EmulationProblem::kRefused
                                : EmulationProblem::kEnded;
      }
      if (--progress->left == 0) {
        progress->done(progress->problem);
      }
    });
  }
}

}  // namespace t1000
