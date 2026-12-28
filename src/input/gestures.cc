// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/gestures.h"

#include <type_traits>

namespace t1000 {

std::optional<Input> InputIn(const Motion& motion) {
  return std::visit(
      [](const auto& what) -> std::optional<Input> {
        if constexpr (std::is_constructible_v<Input, decltype(what)>) {
          return Input(what);
        } else {
          return std::nullopt;
        }
      },
      motion);
}

Motions MakeClick(MouseButton button, int count) {
  Motions motions;
  motions.reserve(static_cast<size_t>(4) * count + 1);
  if (count > 0) {
    motions.emplace_back(Rest::kBeforeClick);
  }
  for (int click = 1; click <= count; ++click) {
    if (click > 1) {
      motions.emplace_back(Rest::kBetweenClicks);
    }
    motions.emplace_back(MouseStroke{true, button, click});
    motions.emplace_back(count > 1 ? Rest::kQuickClick : Rest::kButtonDown);
    motions.emplace_back(MouseStroke{false, button, click});
  }
  return motions;
}

Motions MakeDrag(ViewPoint from, ViewPoint to, MouseButton button) {
  // Pages often wait for some moves before they take it for a drag.
  constexpr int kLeastSteps = 10;
  Motions motions;
  motions.reserve(6);
  motions.emplace_back(GoTo{from});
  motions.emplace_back(MouseStroke{true, button});
  motions.emplace_back(Rest::kBeforeDrag);
  motions.emplace_back(GoTo{to, kLeastSteps});
  motions.emplace_back(Rest::kBeforeDrop);
  motions.emplace_back(MouseStroke{false, button});
  return motions;
}

}  // namespace t1000
