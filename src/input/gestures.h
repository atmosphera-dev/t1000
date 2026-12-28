// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_INPUT_GESTURES_H_
#define T1000_INPUT_GESTURES_H_

#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "engine/input.h"

namespace t1000 {

// In CSS pixels from the upper left corner of the view.
struct ViewPoint {
  int x = 0;
  int y = 0;
};

// What a mouse does. Where the pointer is, and so its way to a place, shows
// only when it is the turn of a gesture: see SessionPointer.

// Something to point at: its middle, and its size if that is known.
struct PointerTarget {
  ViewPoint middle;
  double width = 0;
  double height = 0;
};

// The pointer goes there from where it is.
struct GoTo {
  ViewPoint point;
  int least_steps = 1;
  // Instead of |point|, if that is found out only just before. A person does
  // not always take the very middle.
  std::shared_ptr<const PointerTarget> found{};
};

// A button goes down or up where the pointer is.
struct MouseStroke {
  bool down = true;
  MouseButton button = MouseButton::kLeft;
  int clicks = 1;  // As in PointerInput.
};

// The hand rests for a moment.
enum class Rest {
  kBeforeClick,    // A person looks whether they are there.
  kButtonDown,     // Some pages act when it goes down, others when it goes up.
  kQuickClick,     // The same in a double click.
  kBetweenClicks,  // Of a double click.
  kBeforeDrag,     // The button is down.
  kBeforeDrop,
};

// Or something that is sent as it is.
using Motion = std::variant<GoTo,
                            MouseStroke,
                            Rest,
                            PointerInput,
                            WheelInput,
                            KeyInput,
                            TextInput>;
using Motions = std::vector<Motion>;

// What is sent as it is, or nothing.
std::optional<Input> InputIn(const Motion& motion);

// Where the pointer is. No click if |count| is 0.
Motions MakeClick(MouseButton button, int count);

// What a click at an element came upon.
struct ClickHits {
  struct Hit {
    bool is_meant = false;  // The element, or something in it.
    std::string name;       // What got it, like "<div id=\"menu\">".
  };
  // Nothing if the page has not noticed it.
  std::optional<Hit> down;
  std::optional<Hit> up;
  // What browsers call a click. If the button goes up elsewhere, there may be
  // none, or one for something that has both places in it. One on a label is
  // followed by one on its field.
  std::vector<Hit> clicks;
};

Motions MakeDrag(ViewPoint from, ViewPoint to, MouseButton button);

}  // namespace t1000

#endif  // T1000_INPUT_GESTURES_H_
