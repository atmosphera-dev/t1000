// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PAGE_BOUNDS_H_
#define T1000_PAGE_BOUNDS_H_

#include <optional>

#include "page/tree.h"

namespace t1000 {

// The part that both have in common, or nothing if that has no area.
std::optional<PageRect> Overlap(const PageRect& a, const PageRect& b);

// The part of an element that is inside of the view and of all frames around
// it, or nothing. Other things may still cover it, and a scrolled box inside of
// the page may hide it: what of a box hides is not known.
std::optional<PageRect> PartInView(const PageTree& tree,
                                   const NodePlace& place);

}  // namespace t1000

#endif  // T1000_PAGE_BOUNDS_H_
