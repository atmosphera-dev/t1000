// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/click_note.h"

#include <algorithm>

namespace t1000 {

std::optional<std::string> NoteOnClick(const ClickHits& hits) {
  const auto is_meant = [](const ClickHits::Hit& hit) { return hit.is_meant; };
  if (std::any_of(hits.clicks.begin(), hits.clicks.end(), is_meant)) {
    return std::nullopt;
  }
  if (!hits.down || !hits.up) {
    return "The page has not noticed this click. Something from another site "
           "may be in front of the element: look at page.screenshot.";
  }
  if (hits.down->is_meant && hits.up->is_meant) {
    return "The mouse button went down and up on the element, but the page "
           "made no click of it. The element may be disabled.";
  }
  if (!hits.down->is_meant && !hits.clicks.empty()) {
    return hits.clicks.front().name +
           " got the click, and not the element: that was not what was under "
           "the mouse. Look at page.screenshot.";
  }
  return "The mouse button went down on " + hits.down->name + ", but up on " +
         hits.up->name + ", so the element got no click.";
}

}  // namespace t1000
