// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/private_history.h"

#include <utility>

namespace t1000 {

bool HasOnePageAtMost(const ToolsAnswer& answer) {
  if (answer.state != ToolsAnswer::State::kDone) {
    return false;
  }
  const auto entries = answer.result.find("entries");
  return entries != answer.result.end() && entries->is_array() &&
         entries->size() <= 1;
}

void ClearHistory(ToolsChannel& tools, std::function<void(bool)> done) {
  // What counts is what the history is like afterwards.
  tools.Call("Page.resetNavigationHistory", Json::object(), nullptr);
  tools.Call("Page.getNavigationHistory", Json::object(),
             [done = std::move(done)](const ToolsAnswer& answer) {
               done(HasOnePageAtMost(answer));
             });
}

}  // namespace t1000
