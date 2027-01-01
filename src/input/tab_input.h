// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_INPUT_TAB_INPUT_H_
#define T1000_INPUT_TAB_INPUT_H_

#include <string>
#include <variant>
#include <vector>

#include "input/gestures.h"
#include "input/input_queue.h"
#include "input/keys.h"

namespace t1000 {

// What a caller can do in a tab without naming an element. |held| are keys to
// hold meanwhile, like "Shift" or "Control+Shift".

struct ClickAt {
  ViewPoint point;
  MouseButton button = MouseButton::kLeft;
  int count = 1;  // Up to 3.
  std::string held{};
};

// Goes there at once: a person's pointer, whose way has been passed on already.
struct PointAt {
  ViewPoint point;
};

// Passes these places one after the other.
struct MoveAlong {
  std::vector<ViewPoint> path;
  std::string held{};
};

struct DragFromTo {
  ViewPoint from;
  ViewPoint to;
  MouseButton button = MouseButton::kLeft;
  std::string held{};
};

struct TurnWheel {
  ViewPoint point;
  int right = 0;  // In CSS pixels; see WheelInput.
  int down = 0;
  std::string held{};
  bool is_there = false;  // The pointer, as for PointAt.
  // Chromium carries a box no further than its own size with one turn. These
  // split a longer way into several turns. 0: one turn, whatever comes of it.
  int most_right = 0;
  int most_down = 0;
};

// See ParseKeys().
struct PressKeys {
  std::string keys;
  KeyStroke stroke = KeyStroke::kPress;
};

// A button that stays down until the caller lets go of it.
struct HoldButton {
  ViewPoint point;
  MouseButton button = MouseButton::kLeft;
  bool down = true;
  int clicks = 1;  // 2 for the second click of a double-click.
};

// One stroke of a key of a person's keyboard.
struct KeyEvent {
  KeyInput key;
  std::string name;  // As browsers call it.
  bool down = true;
  bool types = false;  // Its character goes into the page.
};

// Puts text in where the cursor is, in any script.
struct TypeText {
  std::string text;
};

using TabInput = std::variant<ClickAt,
                              PointAt,
                              MoveAlong,
                              DragFromTo,
                              TurnWheel,
                              PressKeys,
                              HoldButton,
                              KeyEvent,
                              TypeText>;

// The most text that goes in at once, in bytes.
inline constexpr size_t kMaxInputText = 1 << 20;

// Whether it can go into a page: not too long, and UTF-8.
bool IsInputText(const std::string& text);

// What the hands do, or kBadInput.
std::variant<Motions, InputResult> MakeMotions(const TabInput& input);

}  // namespace t1000

#endif  // T1000_INPUT_TAB_INPUT_H_
