// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_INTEGRATION_RENDERER_CRASH_H_
#define T1000_TESTS_INTEGRATION_RENDERER_CRASH_H_

#include <string_view>
#include <vector>

#include "session/types.h"

namespace t1000 {

inline constexpr std::string_view kAlloy010ApiHash =
    "9d46f6e01f966e6d39cff66ce2a643df3c95802e";

// How a request may end that meets the end of its page's renderer, in a build
// against the Alloy SDK with |api_hash|. It |may_load| if it can get a new
// renderer in time. Alloy 0.1.0 calls some of these crashes aborted; see "Known
// problem" in docs/DEVELOPMENT.md.
inline std::vector<NavigationOutcome> OutcomesAtRendererCrash(
    std::string_view api_hash,
    bool may_load) {
  std::vector<NavigationOutcome> allowed{NavigationOutcome::kCrashed};
  if (may_load) {
    allowed.push_back(NavigationOutcome::kLoaded);
  }
  if (api_hash == kAlloy010ApiHash) {
    allowed.push_back(NavigationOutcome::kAborted);
  }
  return allowed;
}

}  // namespace t1000

#endif  // T1000_TESTS_INTEGRATION_RENDERER_CRASH_H_
