// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/bounds.h"

#include <algorithm>

namespace t1000 {

std::optional<PageRect> Overlap(const PageRect& a, const PageRect& b) {
  const double left = std::max(a.x, b.x);
  const double top = std::max(a.y, b.y);
  const double right = std::min(a.x + a.width, b.x + b.width);
  const double bottom = std::min(a.y + a.height, b.y + b.height);
  if (right <= left || bottom <= top) {
    return std::nullopt;
  }
  return PageRect{left, top, right - left, bottom - top};
}

std::optional<PageRect> PartInView(const PageTree& tree,
                                   const NodePlace& place) {
  std::optional<PageRect> part = place.node->bounds;
  // The bounds of the root of a frame are what one can see of its page.
  for (NodePlace frame = place; part && frame;) {
    const NodePlace root = tree.Find(frame.frame->id, frame.frame->root);
    part =
        root.node->bounds ? Overlap(*part, *root.node->bounds) : std::nullopt;
    frame = tree.ParentOf(root);
    if (!frame && root.node != tree.Root().node) {
      return std::nullopt;  // Nothing shows this frame.
    }
  }
  return part;
}

}  // namespace t1000
