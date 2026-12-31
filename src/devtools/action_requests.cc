// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/action_requests.h"

#include <algorithm>
#include <iterator>
#include <string_view>

#include "devtools/fields.h"

namespace t1000 {

bool ActionRequests::Hear(const std::string& method, const Json& parameters) {
  if (method == "Network.requestWillBeSent") {
    constexpr std::string_view kThatMatter[] = {"Document", "Stylesheet",
                                                "Script", "XHR", "Fetch"};
    const std::string type = TextOf(parameters, "type");
    if (open_.size() < kMostOpen &&
        std::find(std::begin(kThatMatter), std::end(kThatMatter), type) !=
            std::end(kThatMatter)) {
      open_.insert(TextOf(parameters, "requestId"));
    }
    return false;
  }
  return (method == "Network.loadingFinished" ||
          method == "Network.loadingFailed") &&
         open_.erase(TextOf(parameters, "requestId")) > 0 && open_.empty();
}

}  // namespace t1000
