// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/emulation.h"

#include <algorithm>
#include <string_view>
#include <utility>
#include <vector>

#include "commands/json.h"
#include "devtools/network.h"

namespace t1000 {
namespace {

struct Command {
  std::string method;
  Json parameters;
  // Sets in |to| what the browser does after this.
  void (*apply)(const Emulation& from, Emulation& to);
  // The browser refuses this only if there is nothing to do.
  bool may_be_refused = false;
};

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
  // Chromium refuses to end a locale if this tab has none and another one of
  // the same renderer does.
  Json locale = Json::object();
  if (!wanted.locale.empty()) {
    locale["locale"] = wanted.locale;
  }
  std::vector<Command> commands = {
      {"Emulation.setUserAgentOverride", agent,
       [](const Emulation& from, Emulation& to) {
         to.language = from.language;
       }},
      {"Emulation.setEmulatedMedia",
       {{"features", MediaFeatures(wanted)}},
       [](const Emulation& from, Emulation& to) {
         to.color_scheme = from.color_scheme;
         to.reduced_motion = from.reduced_motion;
       }},
      {"Emulation.setLocaleOverride", locale,
       [](const Emulation& from, Emulation& to) { to.locale = from.locale; },
       wanted.locale.empty()},
      {"Emulation.setTimezoneOverride",
       {{"timezoneId", ""}},
       [](const Emulation&, Emulation& to) { to.timezone.clear(); }},
      {"Emulation.setTouchEmulationEnabled", touch,
       [](const Emulation& from, Emulation& to) { to.touch = from.touch; }},
      {"Network.emulateNetworkConditions", NetworkConditions(wanted.network),
       [](const Emulation& from, Emulation& to) { to.network = from.network; }},
  };
  if (!wanted.timezone.empty()) {
    // After the one that ends what was there: Chromium does not look at the
    // name if it only changes one, and takes anything.
    const auto end = std::find_if(
        commands.begin(), commands.end(), [](const Command& command) {
          return command.method == "Emulation.setTimezoneOverride";
        });
    commands.insert(end + 1, {"Emulation.setTimezoneOverride",
                              {{"timezoneId", wanted.timezone}},
                              [](const Emulation& from, Emulation& to) {
                                to.timezone = from.timezone;
                              }});
  }
  if (wanted.network != Emulation::Network::kAsIs) {
    // Without this it is only for the page itself, not for what that loads.
    // Others may need it as well, so nobody turns it off.
    commands.insert(commands.begin(), {"Network.enable", NetworkBuffers(),
                                       [](const Emulation&, Emulation&) {}});
  }
  return commands;
}

}  // namespace

bool IsLanguage(const std::string& text) {
  constexpr size_t kMost = 100;
  constexpr size_t kLongestPart = 8;
  const auto is_letter = [](char one) {
    return (one >= 'a' && one <= 'z') || (one >= 'A' && one <= 'Z');
  };
  size_t start = 0;
  size_t length = 0;  // Of the latest part.
  while (start <= text.size()) {
    const size_t end = std::min(text.find('-', start), text.size());
    const std::string_view part =
        std::string_view(text).substr(start, end - start);
    const bool is_first = start == 0;
    const bool is_well = std::all_of(part.begin(), part.end(), [&](char one) {
      return is_letter(one) || (!is_first && one >= '0' && one <= '9');
    });
    length = part.size();
    if (!is_well || length < (is_first ? 2 : 1) ||
        length > (is_first ? 3 : kLongestPart)) {
      return false;
    }
    start = end + 1;
  }
  // A single letter only begins something, like the "u" in "de-u-ca-buddhist".
  return length > 1 && text.size() <= kMost;
}

void Emulate(const std::shared_ptr<ToolsChannel>& channel,
             const Emulation& wanted,
             const std::shared_ptr<Emulation>& in_force,
             std::function<void(const EmulationEnd&)> done) {
  struct Progress {
    size_t left;
    EmulationEnd end;  // With the first problem.
    std::function<void(const EmulationEnd&)> done;
  };
  const std::vector<Command> commands = CommandsFor(wanted);
  const auto progress = std::make_shared<Progress>(
      Progress{commands.size(), {}, std::move(done)});
  for (const auto& [method, parameters, apply, may_be_refused] : commands) {
    channel->Call(
        method, parameters,
        [progress, wanted, in_force, apply,
         may_be_refused](const ToolsAnswer& answer) {
          const bool is_refused = answer.state == ToolsAnswer::State::kRefused;
          if (answer.state == ToolsAnswer::State::kDone ||
              (is_refused && may_be_refused)) {
            apply(wanted, *in_force);
          } else if (progress->end.problem == EmulationProblem::kNone) {
            progress->end =
                is_refused
                    ? EmulationEnd{EmulationProblem::kRefused, answer.error}
                    : EmulationEnd{EmulationProblem::kEnded};
          }
          if (--progress->left == 0) {
            progress->done(progress->end);
          }
        });
  }
}

}  // namespace t1000
