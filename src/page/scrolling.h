// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PAGE_SCROLLING_H_
#define T1000_PAGE_SCROLLING_H_

#include <functional>
#include <optional>
#include <string>

#include "input/input_queue.h"
#include "page/tree.h"

namespace t1000 {

// Scrolls one box, by as many equal moves as bring an element nearest to its
// middle.
struct ScrollMove {
  NodePlace box;
  std::string action;  // Alloy's: "scroll-down" and so on.
  int times = 1;
  bool vertical = true;
  int position = 0;  // Where the box will be then.
};

// The next move that brings |place| into view: boxes scroll from the innermost
// one to the page itself. Nothing if it is there, or no box can go further.
std::optional<ScrollMove> NextScroll(const PageTree& tree,
                                     const NodePlace& place);

// A step for InputQueue that goes on until the element is in view, or fails as
// kNotOnScreen. Alloy also has an action for this, "scroll-visible", but it
// stops at the closest edge, where a bar of the page may cover the element.
std::function<StepResult(const PageTree&, NodePlace)> ScrollIntoView();

}  // namespace t1000

#endif  // T1000_PAGE_SCROLLING_H_
