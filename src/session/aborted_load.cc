// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/aborted_load.h"

#include <utility>

namespace t1000 {

bool AbortedLoad::Ended(uint64_t request, uint64_t document, bool again) {
  // The address of a player that is asked for once more tells nothing new.
  const bool is_there = std::exchange(has_arrived_, false) ||
                        (again && !url_.empty() && url_ == media_url_);
  if (is_there) {
    waiting_ = End{request, document, kNavigationAborted};
  }
  return is_there;
}

std::optional<AbortedLoad::End> AbortedLoad::Told(const NavigationState& now) {
  std::optional<End> end = GiveUp();
  if (end && IsMediaPage(now)) {
    end->status = 0;
    media_url_ = now.url;
  }
  if (now.url != url_) {
    url_ = now.url;
    has_arrived_ = now.is_loading;
  }
  return end;
}

std::optional<AbortedLoad::End> AbortedLoad::GiveUp() {
  return std::exchange(waiting_, std::nullopt);
}

bool AbortedLoad::IsMediaPage(const NavigationState& now) const {
  return !now.is_loading && now.url == url_;
}

}  // namespace t1000
