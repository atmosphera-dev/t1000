// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/command.h"

#include <utility>

namespace t1000 {

CommandResult Succeeded(Json value) {
  CommandResult result;
  result.value = std::move(value);
  return result;
}

CommandResult Failed(std::string code, std::string message, Json details) {
  CommandResult result;
  result.error =
      CommandError{std::move(code), std::move(message), std::move(details), {}};
  return result;
}

CommandResult AlwaysVisible(CommandResult result) {
  result.always_visible = true;
  return result;
}

Json ErrorJson(const CommandError& error) {
  Json json = {{"code", error.code}, {"message", error.message}};
  if (!error.details.is_null()) {
    json["details"] = error.details;
  }
  if (!error.events.is_null()) {
    json["events"] = error.events;
  }
  return json;
}

const char* NameOf(PageUse use) {
  switch (use) {
    case PageUse::kNone:
      return "none";
    case PageUse::kFilter:
      return "filter";
    case PageUse::kSee:
      return "see";
    case PageUse::kAct:
      return "act";
  }
  return "unknown";
}

}  // namespace t1000
