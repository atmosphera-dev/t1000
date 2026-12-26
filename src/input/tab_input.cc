// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/tab_input.h"

#include <iterator>
#include <optional>

#include "core/utf8.h"

namespace t1000 {
namespace {

using Inputs = std::vector<Input>;
using Made = std::variant<Inputs, InputResult>;

InputResult Bad(const std::string& why) {
  return {InputError::kBadInput, why};
}

// Presses the keys |held| before |inputs| and releases them after.
Made WhileHolding(const std::string& held, Inputs inputs) {
  if (held.empty()) {
    return inputs;
  }
  const auto chord = ParseKeys(held);
  if (!chord || ModifierOf(chord->key) == 0) {
    return Bad("cannot hold \"" + held + "\"");
  }
  Inputs all = MakeKeyInput(*chord, KeyStroke::kDown);
  std::move(inputs.begin(), inputs.end(), std::back_inserter(all));
  Inputs up = MakeKeyInput(*chord, KeyStroke::kUp);
  std::move(up.begin(), up.end(), std::back_inserter(all));
  return all;
}

Made Make(const ClickAt& click) {
  if (click.count < 1 || click.count > 3) {
    return Bad("a click counts 1 to 3");
  }
  return WhileHolding(click.held,
                      MakeClick(click.point, click.button, click.count));
}

Made Make(const PointAt& point) {
  PointerInput move;
  move.x = point.point.x;
  move.y = point.point.y;
  return Inputs{move};
}

Made Make(const DragFromTo& drag) {
  return WhileHolding(drag.held, MakeDrag(drag.from, drag.to, drag.button));
}

Made Make(const TurnWheel& wheel) {
  return WhileHolding(wheel.held,
                      MakeWheel(wheel.point, wheel.right, wheel.down));
}

Made Make(const PressKeys& press) {
  const auto chord = ParseKeys(press.keys);
  if (!chord) {
    return Bad("no such key: \"" + press.keys + "\"");
  }
  return MakeKeyInput(*chord, press.stroke);
}

Made Make(const HoldButton& hold) {
  Inputs inputs = std::get<Inputs>(Make(PointAt{hold.point}));
  PointerInput button = std::get<PointerInput>(inputs[0]);
  button.kind = hold.down ? PointerInput::Kind::kDown : PointerInput::Kind::kUp;
  button.button = hold.button;
  button.clicks = hold.clicks;
  inputs.push_back(button);
  return inputs;
}

Made Make(const KeyEvent& event) {
  KeyInput key = event.key;
  key.kind = event.down ? KeyInput::Kind::kDown : KeyInput::Kind::kUp;
  Inputs inputs = {key};
  if (event.down && event.types) {
    key.kind = KeyInput::Kind::kCharacter;
    inputs.push_back(key);
  }
  return inputs;
}

Made Make(const TypeText& type) {
  if (type.text.empty() || !IsInputText(type.text)) {
    return Bad("the text is empty, too long or not UTF-8");
  }
  return Inputs{TextInput{type.text}};
}

}  // namespace

bool IsInputText(const std::string& text) {
  return text.size() <= kMaxInputText && IsUtf8(text);
}

std::variant<std::vector<Input>, InputResult> MakeInputs(
    const TabInput& input) {
  return std::visit([](const auto& what) { return Make(what); }, input);
}

}  // namespace t1000
