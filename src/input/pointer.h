// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_INPUT_POINTER_H_
#define T1000_INPUT_POINTER_H_

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "core/task_queue.h"
#include "engine/input.h"
#include "engine/view_geometry.h"
#include "input/gestures.h"

namespace t1000 {

// How the pointer gets to a place.
enum class PointerStyle {
  kDirect,   // Straight, in even steps, as fast as the page can see them.
  kNatural,  // As with a person's hand.
};

// "direct" and "natural".
std::optional<PointerStyle> FindPointerStyle(std::string_view name);

struct PointerOptions {
  PointerStyle style = PointerStyle::kDirect;
  uint64_t seed = 1;  // Whatever varies comes from it.
};

// Numbers that look random, and are the same for the same seed on any machine.
class SeededNumbers {
 public:
  explicit SeededNumbers(uint64_t seed) : state_(seed) {}
  // From |least| to |most|, both included.
  int Between(int least, int most);

 private:
  uint64_t state_;
};

// The mouse pointer of one session. There is only one, as at a desk: people and
// agents share it, and it goes along from tab to tab. So a page cannot see from
// a jump who moves it.
class SessionPointer {
 public:
  struct Step {
    ViewPoint point;
    TaskQueue::Duration pause{};  // Before it.
  };

  explicit SessionPointer(const PointerOptions& options)
      : style_(options.style), numbers_(options.seed) {}

  // Where it was sent last. Nothing before the first time.
  const std::optional<ViewPoint>& place() const { return place_; }
  // The page has got this.
  void Note(const Input& input);

  // The places it passes on its way in a view of this size, and the one it goes
  // to. If it is not in the view, it comes in at the edge that is nearest.
  std::vector<Step> WayTo(const GoTo& to, const ViewSize& view);

  // How long it rests now. May be 0.
  TaskQueue::Duration RestFor(Rest rest);

 private:
  // One movement of the hand: slow at its start and end, and a little bent, by
  // up to |bend| to one side.
  struct Movement {
    double right = 0;
    double down = 0;
    double bend = 0;
    int steps = 1;
    TaskQueue::Duration pause{};  // Before it.
  };

  std::vector<Movement> MovementsFor(double right,
                                     double down,
                                     double size,
                                     int least_steps);
  // Where on |target| a person points to.
  ViewPoint SpotOn(const PointerTarget& target);
  // From |least| to |most| times.
  double Part(double least, double most);

  const PointerStyle style_;
  std::optional<ViewPoint> place_;
  SeededNumbers numbers_;
};

}  // namespace t1000

#endif  // T1000_INPUT_POINTER_H_
