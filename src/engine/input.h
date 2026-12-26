// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_INPUT_H_
#define T1000_ENGINE_INPUT_H_

#include <cstdint>
#include <string>
#include <variant>

namespace t1000 {

// One event of a person's or an agent's input, as an engine takes it.

// What is held while something happens, as a sum of these.
inline constexpr uint32_t kShiftHeld = 1 << 1;
inline constexpr uint32_t kControlHeld = 1 << 2;
inline constexpr uint32_t kAltHeld = 1 << 3;
inline constexpr uint32_t kLeftButtonHeld = 1 << 4;
inline constexpr uint32_t kMiddleButtonHeld = 1 << 5;
inline constexpr uint32_t kRightButtonHeld = 1 << 6;
inline constexpr uint32_t kMetaHeld = 1 << 7;

enum class MouseButton { kLeft, kMiddle, kRight };

// Positions are in CSS pixels from the upper left corner of the view.

struct PointerInput {
  enum class Kind { kMove, kDown, kUp };
  Kind kind = Kind::kMove;
  int x = 0;
  int y = 0;
  MouseButton button = MouseButton::kLeft;  // Not for a move.
  int clicks = 1;     // 2 for the second click of a double-click.
  uint32_t held = 0;  // With the button itself when it goes down.
  // For a step on the pointer's way: 1 and 2 by turns. Browsers join all moves
  // that are alike and come before the page draws again, so that it sees only
  // the last. It sees each of these.
  int step = 0;
};

struct WheelInput {
  int x = 0;
  int y = 0;
  // How far the content moves out of sight at the left and at the top, in CSS
  // pixels.
  int right = 0;
  int down = 0;
  uint32_t held = 0;
};

struct KeyInput {
  enum class Kind { kDown, kUp, kCharacter };
  Kind kind = Kind::kDown;
  int windows_code = 0;  // As in Windows; pages see it as keyCode.
  int native_code = 0;   // As in X11: the place of the key.
  char16_t character = 0;
  char16_t plain_character = 0;  // Without Shift.
  // The character is from the keyboard of a person, who may have any layout and
  // Caps Lock, so what is held does not change it.
  bool as_typed = false;
  uint32_t held = 0;
};

// Text put in at the cursor, whatever keyboard it would take.
struct TextInput {
  std::string text;  // UTF-8.
};

// Gives the view the keyboard focus.
struct FocusInput {};

// Something done to an element, without the pointer or keys. The action has the
// name Alloy uses.
struct ElementInput {
  std::string frame;
  uint64_t frame_incarnation = 0;
  int32_t node = 0;
  uint64_t node_incarnation = 0;
  std::string action;
  std::string value;        // For "set-value".
  int selection_start = 0;  // For "selection", in UTF-16 units.
  int selection_end = 0;
};

using Input = std::variant<PointerInput,
                           WheelInput,
                           KeyInput,
                           TextInput,
                           FocusInput,
                           ElementInput>;

}  // namespace t1000

#endif  // T1000_ENGINE_INPUT_H_
