// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_ACTION_REQUESTS_H_
#define T1000_DEVTOOLS_ACTION_REQUESTS_H_

#include <cstddef>
#include <set>
#include <string>

#include "commands/json.h"

namespace t1000 {

// The requests that a page has begun since an action and that may still change
// what it says. Not pictures, sound, or connections that stay open.
class ActionRequests {
 public:
  // Takes the events of the developer tools. True if with this one the last
  // open request has ended.
  bool Hear(const std::string& method, const Json& parameters);

  bool has_open() const { return !open_.empty(); }

 private:
  // A page can begin as many as it likes.
  static constexpr size_t kMostOpen = 1000;

  std::set<std::string> open_;  // By the ID of the tools.
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_ACTION_REQUESTS_H_
