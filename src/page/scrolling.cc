// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/scrolling.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <utility>

#include "page/actions.h"

namespace t1000 {
namespace {

// Chromium moves a box by this part of its size.
constexpr double kMovePart = 0.8;

// For one element. A page can grow as fast as it is scrolled, and other input
// has to wait meanwhile.
constexpr int kMostMoves = 2000;

// A box that has not moved for this long has arrived. A page's script may
// choose another place than we asked for.
constexpr std::chrono::seconds kSettled{1};
// So often. Some pages always go back to where they were.
constexpr int kMostSurprises = 5;

double MiddleOf(double start, double size) {
  return start + size / 2;
}

// How to scroll along one axis so that |middle| comes into the box that goes
// from |start| over |size|.
std::optional<ScrollMove> MoveAlong(const std::optional<ScrollRange>& range,
                                    double start,
                                    double size,
                                    double middle) {
  if (!range || size <= 0 || (middle >= start && middle < start + size)) {
    return std::nullopt;
  }
  const double distance = middle - MiddleOf(start, size);
  const bool forward = distance > 0;
  if (range->position == (forward ? range->max : range->min)) {
    return std::nullopt;
  }
  const double step = std::max(1.0, std::floor(size * kMovePart));
  const double wanted = std::max(1.0, std::round(std::abs(distance) / step));
  const double possible = std::ceil(
      std::abs(double(forward ? range->max : range->min) - range->position) /
      step);
  ScrollMove move;
  move.times = static_cast<int>(std::min(wanted, possible));
  move.position = static_cast<int>(
      std::clamp(range->position + (forward ? 1 : -1) * move.times * step,
                 double(range->min), double(range->max)));
  return move;
}

int PositionOf(const NodePlace& box, bool vertical) {
  const auto& range = vertical ? box.node->scroll_y : box.node->scroll_x;
  return range ? range->position : 0;
}

bool HasReached(const ScrollMove& move, const NodePlace& box) {
  const int position = PositionOf(box, move.vertical);
  const bool forward =
      move.action == "scroll-down" || move.action == "scroll-right";
  return forward ? position >= move.position : position <= move.position;
}

SendIt Scroll(const PageTree& tree,
              const NodePlace& box,
              const std::string& action) {
  ElementInput input;
  input.frame = box.frame->id;
  input.frame_incarnation = box.frame->incarnation;
  input.node = box.node->id;
  input.node_incarnation = box.node->incarnation;
  input.action = action;
  return {input, tree.geometry(), /*more=*/true};
}

// What has been decided and not yet been seen on the page.
struct Progress {
  bool moving = false;
  ScrollMove move;  // Its |box| is not used: the page may be described anew.
  std::string frame;
  int32_t node = 0;
  int left = 0;      // Of the |move.times|.
  int position = 0;  // Of the box, when last seen.
  // For all boxes:
  int sent = 0;
  int surprises = 0;
};

}  // namespace

std::optional<ScrollMove> NextScroll(const PageTree& tree,
                                     const NodePlace& place) {
  if (!place.node->bounds) {
    return std::nullopt;
  }
  const PageRect& element = *place.node->bounds;
  for (NodePlace box = tree.ParentOf(place); box; box = tree.ParentOf(box)) {
    if (!box.node->scrollable || !box.node->bounds) {
      continue;
    }
    const PageRect& bounds = *box.node->bounds;
    auto move = MoveAlong(box.node->scroll_y, bounds.y, bounds.height,
                          MiddleOf(element.y, element.height));
    if (move) {
      move->vertical = true;
      move->action = move->position > box.node->scroll_y->position
                         ? "scroll-down"
                         : "scroll-up";
    } else {
      move = MoveAlong(box.node->scroll_x, bounds.x, bounds.width,
                       MiddleOf(element.x, element.width));
      if (move) {
        move->vertical = false;
        move->action = move->position > box.node->scroll_x->position
                           ? "scroll-right"
                           : "scroll-left";
      }
    }
    if (move) {
      move->box = box;
      return move;
    }
  }
  return std::nullopt;
}

std::function<StepResult(const PageTree&, NodePlace)> ScrollIntoView() {
  const auto progress = std::make_shared<Progress>();
  return [progress](const PageTree& tree, NodePlace place) -> StepResult {
    if (progress->moving) {
      const NodePlace box = tree.Find(progress->frame, progress->node);
      // A script of the page may have gone further than we have asked so far.
      if (box && HasReached(progress->move, box)) {
        progress->left = 0;
      }
      if (box && progress->left > 0) {
        --progress->left;
        if (++progress->sent > kMostMoves) {
          return InputResult{InputError::kNotOnScreen, "it is too far away"};
        }
        return Scroll(tree, box, progress->move.action);
      }
      // Each move may be rounded.
      if (box && std::abs(PositionOf(box, progress->move.vertical) -
                          progress->move.position) > progress->move.times) {
        const int position = PositionOf(box, progress->move.vertical);
        const bool moved =
            std::exchange(progress->position, position) != position;
        return AskAgain{InputError::kNotOnScreen, kSettled, moved, [progress] {
                          progress->moving = false;
                          ++progress->surprises;
                        }};
      }
      progress->moving = false;
    }
    if (!place.node->bounds) {
      // The engine tells of a frame before it knows where that is.
      return AskAgain{InputError::kNotOnScreen};
    }
    const auto move = NextScroll(tree, place);
    if (!move) {
      return TargetOn(tree, place) ? StepResult(NothingToDo())
                                   : InputResult{InputError::kNotOnScreen, ""};
    }
    if (++progress->sent > kMostMoves) {
      return InputResult{InputError::kNotOnScreen, "it is too far away"};
    }
    if (progress->surprises > kMostSurprises) {
      return InputResult{InputError::kNotOnScreen,
                         "the page scrolls to other places"};
    }
    *progress = {true,
                 *move,
                 move->box.frame->id,
                 move->box.node->id,
                 move->times - 1,
                 PositionOf(move->box, move->vertical),
                 progress->sent,
                 progress->surprises};
    return Scroll(tree, move->box, move->action);
  };
}

}  // namespace t1000
