// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_INPUT_POINTER_H_
#define T1000_INPUT_POINTER_H_

#include <cstdint>
#include <optional>
#include <vector>

#include "core/task_queue.h"
#include "engine/input.h"
#include "engine/view_geometry.h"
#include "input/gestures.h"

namespace t1000 {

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
  explicit SessionPointer(uint64_t seed) : numbers_(seed) {}

  // Where it was sent last. Nothing before the first time.
  const std::optional<ViewPoint>& place() const { return place_; }
  // The page has got this.
  void Note(const Input& input);

  // The places it passes on its way to |to| in a view of this size, and |to|.
  // One that is not in the view comes in at the edge that is nearest.
  std::vector<ViewPoint> WayTo(const GoTo& to, const ViewSize& view) const;

  // How long it rests now.
  TaskQueue::Duration RestFor(Rest rest);

 private:
  std::optional<ViewPoint> place_;
  SeededNumbers numbers_;
};

}  // namespace t1000

#endif  // T1000_INPUT_POINTER_H_
