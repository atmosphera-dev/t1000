// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_PAGE_LOADS_H_
#define T1000_DEVTOOLS_PAGE_LOADS_H_

#include <cstddef>
#include <deque>
#include <optional>
#include <string>
#include <utility>

#include "commands/json.h"

namespace t1000 {

// Follows in the events of a tab's developer tools how its pages came there.
// All but new ones may remember what was before them: a page knows the address
// of the one that led to it, also after a reload.
class PageLoads {
 public:
  enum class Kind {
    kNew,      // By an address, or from the page before it.
    kReload,   // By whomever, also by the page itself.
    kHistory,  // By going back or forward.
    kUnknown,  // Its beginning was not told.
  };
  static constexpr size_t kMostOpen = 100;  // Frames load, too.

  // How the page has come, if this event says that the tab has another one.
  std::optional<Kind> Hear(const std::string& method, const Json& parameters);

 private:
  std::deque<std::pair<std::string, Kind>> open_;  // By the number of the load.
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_PAGE_LOADS_H_
