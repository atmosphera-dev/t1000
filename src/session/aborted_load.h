// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_ABORTED_LOAD_H_
#define T1000_SESSION_ABORTED_LOAD_H_

#include <cstdint>
#include <optional>
#include <string>

#include "engine/engine.h"

namespace t1000 {

// Alloy says of a link straight to a film or a sound file that its load was
// aborted, although the page with the player is there: Chromium drops the first
// request for such a file on purpose, and the player asks for it again. Of a
// download it says the same. This tells the two apart by what else is told of
// the tab, so the end of such a load waits here for the next word.
//
// All of this can go once Alloy gives these loads the end they have: "A link
// straight to a video or sound file is called aborted" in T1000's feedback on
// Alloy 0.3.5.
class AbortedLoad {
 public:
  struct End {
    uint64_t request = 0;
    uint64_t document = 0;
    int status = 0;  // 0, as for all pages without one, or that it was aborted.

    bool operator==(const End&) const = default;
  };

  // A load has ended as aborted. True if the end has to wait. |again| says that
  // it was for the address where the tab was already.
  bool Ended(uint64_t request, uint64_t document, bool again);
  // Another load has ended, in whatever way.
  void OtherEnded() { has_arrived_ = false; }
  // The engine says where the tab is now. Returns the end that has waited.
  std::optional<End> Told(const NavigationState& now);
  // Nothing is told about it, or not in time.
  std::optional<End> GiveUp();

 private:
  // Whether the load that waits has led to a page with a player. A download
  // never gets to its address, and a page that leads on to the next one while
  // it loads is still loading then. One that stops its own load counts as well:
  // it is there, too, and nothing more of it comes.
  bool IsMediaPage(const NavigationState& now) const;

  std::string url_;        // Where the tab is.
  std::string media_url_;  // Of the last such page.
  // The load that goes on, or ended last, has brought the tab where it is.
  bool has_arrived_ = false;
  std::optional<End> waiting_;
};

}  // namespace t1000

#endif  // T1000_SESSION_ABORTED_LOAD_H_
