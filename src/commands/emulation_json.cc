// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/emulation_json.h"

namespace t1000 {

Json EmulationJson(const Emulation& emulation) {
  Json json = Json::object();
  if (emulation.color_scheme != Emulation::ColorScheme::kAsIs) {
    json["color_scheme"] =
        emulation.color_scheme == Emulation::ColorScheme::kDark ? "dark"
                                                                : "light";
  }
  if (emulation.reduced_motion) {
    json["reduced_motion"] = true;
  }
  if (emulation.touch) {
    json["touch"] = true;
  }
  if (emulation.network != Emulation::Network::kAsIs) {
    json["network"] =
        emulation.network == Emulation::Network::kOffline ? "offline" : "slow";
  }
  if (!emulation.language.empty()) {
    json["language"] = emulation.language;
  }
  if (!emulation.locale.empty()) {
    json["locale"] = emulation.locale;
  }
  if (!emulation.timezone.empty()) {
    json["timezone"] = emulation.timezone;
  }
  return json;
}

}  // namespace t1000
