// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Lets GoogleTest print the types of input/ and engine/input.h. Include it in
// every test that compares them.
#ifndef T1000_TESTS_PRINT_INPUT_H_
#define T1000_TESTS_PRINT_INPUT_H_

#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <variant>
#include <vector>

#include "input/input_queue.h"

namespace t1000 {

inline void PrintTo(InputError error, std::ostream* out) {
  constexpr const char* kNames[] = {
      "kUnknownTab",       "kNotReady",         "kClosed",
      "kUnknownReference", "kStaleReference",   "kNavigatedReference",
      "kHistoryReference", "kForwardReference", "kReloadedReference",
      "kUnsupported",      "kUnknownOption",    "kNotOnScreen",
      "kBadInput",         "kNoPicture",        "kPageChanged",
      "kRefused",          "kNoAnswer",         "kCallerGone",
      "kExcluded",         "kNotInControl",     "kBlindfoldChanged",
      "kDialogOpen"};
  *out << kNames[static_cast<size_t>(error)];
}

inline void PrintTo(const InputResult& result, std::ostream* out) {
  *out << (result.error ? testing::PrintToString(*result.error) : "accepted")
       << " \"" << result.detail << "\"";
}

// The keys and buttons in |held|: "SCAM" for the keys, "lmr" for the buttons.
inline std::string DescribeHeld(uint32_t held) {
  std::string text;
  const std::pair<uint32_t, char> flags[] = {
      {kShiftHeld, 'S'},      {kControlHeld, 'C'},    {kAltHeld, 'A'},
      {kMetaHeld, 'M'},       {kLeftButtonHeld, 'l'}, {kMiddleButtonHeld, 'm'},
      {kRightButtonHeld, 'r'}};
  for (const auto& [flag, letter] : flags) {
    if (held & flag) {
      text += letter;
    }
  }
  return text.empty() ? "" : " " + text;
}

// Like "down 10,20 left x1 Cl", "key down 65 C", "char a", "text hi", "focus",
// "default main/7".
inline std::string Describe(const Input& input) {
  if (const auto* const pointer = std::get_if<PointerInput>(&input)) {
    const std::string at =
        std::to_string(pointer->x) + "," + std::to_string(pointer->y);
    if (pointer->kind == PointerInput::Kind::kMove) {
      return "move " + at + DescribeHeld(pointer->held);
    }
    const char* const buttons[] = {"left", "middle", "right"};
    return (pointer->kind == PointerInput::Kind::kDown ? "down " : "up ") + at +
           " " + buttons[static_cast<int>(pointer->button)] + " x" +
           std::to_string(pointer->clicks) + DescribeHeld(pointer->held);
  }
  if (const auto* const wheel = std::get_if<WheelInput>(&input)) {
    return "wheel " + std::to_string(wheel->x) + "," +
           std::to_string(wheel->y) + " by " + std::to_string(wheel->right) +
           "," + std::to_string(wheel->down) + DescribeHeld(wheel->held);
  }
  if (const auto* const key = std::get_if<KeyInput>(&input)) {
    if (key->kind == KeyInput::Kind::kCharacter) {
      return "char " + std::to_string(key->character) + DescribeHeld(key->held);
    }
    return (key->kind == KeyInput::Kind::kDown ? "key down " : "key up ") +
           std::to_string(key->windows_code) + DescribeHeld(key->held);
  }
  if (const auto* const text = std::get_if<TextInput>(&input)) {
    return "text " + text->text;
  }
  if (const auto* const element = std::get_if<ElementInput>(&input)) {
    return element->action + " " + element->frame + "/" +
           std::to_string(element->node) +
           (element->value.empty() ? "" : " " + element->value);
  }
  return "focus";
}

// Whether it is a step on the pointer's way, and |next| goes on.
inline bool IsOnTheWay(const Input& input, const Input& next) {
  const auto* const move = std::get_if<PointerInput>(&input);
  const auto* const other = std::get_if<PointerInput>(&next);
  return move && move->step != 0 && other && other->step != 0;
}

inline std::string Describe(const Motion& motion) {
  if (const auto* const go = std::get_if<GoTo>(&motion)) {
    return "go to " + std::to_string(go->point.x) + "," +
           std::to_string(go->point.y);
  }
  if (const auto* const stroke = std::get_if<MouseStroke>(&motion)) {
    const char* const buttons[] = {"left", "middle", "right"};
    return std::string(stroke->down ? "down " : "up ") +
           buttons[static_cast<int>(stroke->button)] + " x" +
           std::to_string(stroke->clicks);
  }
  return std::holds_alternative<Rest>(motion) ? "rest"
                                              : Describe(*InputIn(motion));
}

inline std::vector<std::string> Describe(const Motions& motions) {
  std::vector<std::string> texts;
  for (const Motion& motion : motions) {
    texts.push_back(Describe(motion));
  }
  return texts;
}

inline std::vector<std::string> Describe(const std::vector<Input>& inputs) {
  std::vector<std::string> texts;
  for (const Input& input : inputs) {
    texts.push_back(Describe(input));
  }
  return texts;
}

}  // namespace t1000

#endif  // T1000_TESTS_PRINT_INPUT_H_
