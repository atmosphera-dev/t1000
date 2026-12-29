// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/pointer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace t1000 {
namespace {

// In CSS pixels. Everything that is at least twice as large notices the pointer
// for sure.
constexpr double kStep = 10;
// More would take longer than a person notices.
constexpr int kMostSteps = 110;
// Between two steps of a hand. Browsers tell pages about as often.
constexpr std::chrono::milliseconds kFrame{16};
// Of what a person points at, if nobody says how large it is.
constexpr double kUsualSize = 20;

bool operator==(ViewPoint a, ViewPoint b) {
  return a.x == b.x && a.y == b.y;
}

ViewPoint Rounded(double x, double y) {
  const auto round = [](double number) {
    constexpr double kMost = std::numeric_limits<int>::max();
    return static_cast<int>(std::lround(std::clamp(number, -kMost, kMost)));
  };
  return {round(x), round(y)};
}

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

std::vector<SessionPointer::Step> StraightWay(ViewPoint from,
                                              double right,
                                              double down,
                                              int least_steps) {
  const int steps = std::max(
      least_steps,
      static_cast<int>(std::clamp(std::ceil(std::hypot(right, down) / kStep),
                                  1.0, double(kMostSteps))));
  std::vector<SessionPointer::Step> way;
  way.reserve(steps);
  for (int step = 1; step <= steps; ++step) {
    way.push_back(
        {Rounded(from.x + right * step / steps, from.y + down * step / steps)});
  }
  return way;
}

// How much of its way a hand has done after this part of the time: slow at the
// start and at the end (minimum jerk).
double PartOfWay(double time) {
  return time * time * time * (10 + time * (6 * time - 15));
}

// In so many milliseconds.
int StepsIn(double time) {
  return static_cast<int>(std::ceil(time / kFrame.count()));
}

}  // namespace

std::optional<PointerStyle> FindPointerStyle(std::string_view name) {
  return name == "direct"    ? std::optional(PointerStyle::kDirect)
         : name == "natural" ? std::optional(PointerStyle::kNatural)
                             : std::nullopt;
}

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

std::vector<SessionPointer::Step> SessionPointer::WayTo(const GoTo& go,
                                                        const ViewSize& view) {
  const bool is_natural = style_ == PointerStyle::kNatural;
  const ViewPoint to = !go.found    ? go.point
                       : is_natural ? SpotOn(*go.found)
                                    : go.found->middle;
  const bool has_view = view.width > 0 && view.height > 0;
  const auto inside = [&view, has_view](ViewPoint point) {
    return has_view ? ViewPoint{std::clamp(point.x, 0, view.width - 1),
                                std::clamp(point.y, 0, view.height - 1)}
                    : point;
  };
  const ViewPoint from = !has_view ? to
                         : place_  ? inside(*place_)
                                   : EntryFor(to, view);
  const double right = double(to.x) - from.x;
  const double down = double(to.y) - from.y;
  if (!is_natural) {
    return StraightWay(from, right, down, go.least_steps);
  }
  const double size =
      go.found ? std::min(go.found->width, go.found->height) : kUsualSize;
  std::vector<Step> way;
  double x = from.x;
  double y = from.y;
  ViewPoint last = from;
  TaskQueue::Duration pause{};
  for (const Movement& movement :
       MovementsFor(right, down, size, go.least_steps)) {
    const double length = std::hypot(movement.right, movement.down);
    pause += movement.pause;
    for (int step = 1; step <= movement.steps; ++step) {
      const double part = PartOfWay(double(step) / movement.steps);
      const double aside =
          length > 0 ? 4 * part * (1 - part) * movement.bend / length : 0;
      const ViewPoint point =
          inside(Rounded(x + movement.right * part - movement.down * aside,
                         y + movement.down * part + movement.right * aside));
      pause += kFrame;
      // A mouse says nothing while it does not move.
      if (go.least_steps > 1 || !(point == last)) {
        way.push_back({point, pause});
        pause = {};
      }
      last = point;
    }
    x += movement.right;
    y += movement.down;
  }
  // Also if it is there already, or if that is outside of the view.
  if (way.empty() || !(way.back().point == to)) {
    way.push_back({to, pause});
  }
  return way;
}

std::vector<SessionPointer::Movement> SessionPointer::MovementsFor(
    double right,
    double down,
    double size,
    int least_steps) {
  const double distance = std::hypot(right, down);
  const double target = std::clamp(size, 4.0, 200.0);
  // Fitts's law: far and small things take longer.
  const double time =
      (90 + 110 * std::log2(distance / target + 1)) * Part(0.85, 1.25);
  Movement first{right, down, std::min(distance, 600.0) * Part(-0.1, 0.1),
                 std::max(least_steps, StepsIn(time))};
  if (distance < 30) {
    return {first};
  }
  // It does not hit the spot at once.
  std::vector<Movement> movements;
  const int corrections = numbers_.Between(1, distance > 10 * target ? 2 : 1);
  double miss = std::min({distance * 0.05, target * 0.6, 25.0});
  for (int i = 0; i < corrections; ++i) {
    const double off_right = miss * Part(-1, 1);
    const double off_down = miss * Part(-1, 1);
    Movement next{-off_right, -off_down, 0, StepsIn(70 * Part(0.8, 1.6)),
                  std::chrono::milliseconds(numbers_.Between(30, 90))};
    Movement& before = i == 0 ? first : movements.back();
    before.right += off_right;
    before.down += off_down;
    if (i == 0) {
      movements.push_back(first);
    }
    movements.push_back(next);
    miss /= 3;
  }
  return movements;
}

ViewPoint SessionPointer::SpotOn(const PointerTarget& target) {
  // In its middle half, mostly near the middle.
  const auto off = [this](double size) {
    // The middle is a whole pixel, up to one beside the real one, and so is the
    // spot. That matters only if the target is about as narrow.
    constexpr double kNarrow = 6;
    const double part = Part(0, 1) + Part(0, 1) - 1;
    return size < kNarrow ? 0 : size / 4 * part;
  };
  const double right = off(target.width);
  const double down = off(target.height);
  return Rounded(target.middle.x + right, target.middle.y + down);
}

double SessionPointer::Part(double least, double most) {
  constexpr int kParts = 1'000'000;
  return least + (most - least) * numbers_.Between(0, kParts) / kParts;
}

TaskQueue::Duration SessionPointer::RestFor(Rest rest) {
  const auto between = [this](int least, int most) {
    return std::chrono::milliseconds(numbers_.Between(least, most));
  };
  if (style_ == PointerStyle::kDirect) {
    // Long enough for a page to draw in between, and short enough for two
    // clicks to count as a double click.
    return rest == Rest::kBeforeClick ? TaskQueue::Duration::zero()
                                      : between(40, 90);
  }
  switch (rest) {
    case Rest::kBeforeClick:
      return between(60, 220);
    case Rest::kButtonDown:
      return numbers_.Between(1, 12) == 1 ? between(250, 600)
                                          : between(60, 160);
    // Both together have to stay far below half a second.
    case Rest::kQuickClick:
      return between(50, 110);
    case Rest::kBetweenClicks:
      return between(60, 180);
    case Rest::kBeforeDrag:
    case Rest::kBeforeDrop:
      return between(80, 250);
  }
  return {};
}

}  // namespace t1000
