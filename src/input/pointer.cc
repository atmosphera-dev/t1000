// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/pointer.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace t1000 {
namespace {

// In CSS pixels. Everything that is at least twice as large notices the pointer
// for sure.
constexpr double kStep = 10;
// More would take longer than a person notices.
constexpr int kMostSteps = 110;

// Where it comes in to get to |to|: at the nearest edge.
ViewPoint EntryFor(ViewPoint to, const ViewSize& view) {
  const int right = view.width - 1;
  const int bottom = view.height - 1;
  const int nearest = std::min({to.x, right - to.x, to.y, bottom - to.y});
  if (nearest == to.x) {
    return {0, to.y};
  }
  if (nearest == right - to.x) {
    return {right, to.y};
  }
  return {to.x, nearest == to.y ? 0 : bottom};
}

}  // namespace

int SeededNumbers::Between(int least, int most) {
  // SplitMix64. The library's distributions differ from one to the next.
  state_ += 0x9E3779B97F4A7C15;
  uint64_t number = state_;
  number = (number ^ (number >> 30)) * 0xBF58476D1CE4E5B9;
  number = (number ^ (number >> 27)) * 0x94D049BB133111EB;
  number ^= number >> 31;
  return least +
         static_cast<int>(number % (static_cast<uint64_t>(most - least) + 1));
}

void SessionPointer::Note(const Input& input) {
  if (const auto* const pointer = std::get_if<PointerInput>(&input)) {
    place_ = ViewPoint{pointer->x, pointer->y};
  } else if (const auto* const wheel = std::get_if<WheelInput>(&input)) {
    place_ = ViewPoint{wheel->x, wheel->y};
  }
}

std::vector<ViewPoint> SessionPointer::WayTo(const GoTo& go,
                                             const ViewSize& view) const {
  const ViewPoint to = go.found ? *go.found : go.point;
  ViewPoint from = to;
  if (view.width > 0 && view.height > 0) {
    from = place_ ? ViewPoint{std::clamp(place_->x, 0, view.width - 1),
                              std::clamp(place_->y, 0, view.height - 1)}
                  : EntryFor(to, view);
  }
  const double right = double(to.x) - from.x;
  const double down = double(to.y) - from.y;
  const int steps = std::max(
      go.least_steps,
      static_cast<int>(std::clamp(std::ceil(std::hypot(right, down) / kStep),
                                  1.0, double(kMostSteps))));
  std::vector<ViewPoint> way;
  way.reserve(steps);
  for (int step = 1; step <= steps; ++step) {
    way.push_back(
        {static_cast<int>(std::lround(from.x + right * step / steps)),
         static_cast<int>(std::lround(from.y + down * step / steps))});
  }
  return way;
}

TaskQueue::Duration SessionPointer::RestFor(Rest) {
  // Long enough for a page to draw in between, and short enough for two clicks
  // to count as a double click.
  return std::chrono::milliseconds(numbers_.Between(40, 90));
}

}  // namespace t1000
