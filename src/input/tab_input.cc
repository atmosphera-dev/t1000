// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/tab_input.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <optional>
#include <utility>

#include "core/utf8.h"

namespace t1000 {
namespace {

using Made = std::variant<Motions, InputResult>;

// Of the wheel at once. Each is a message to the browser.
constexpr int kMostTurns = 1000;

InputResult Bad(const std::string& why) {
  return {InputError::kBadInput, why};
}

Motions Press(const KeyChord& chord, KeyStroke stroke) {
  Motions motions;
  for (const Input& input : MakeKeyInput(chord, stroke)) {
    motions.emplace_back(std::get<KeyInput>(input));
  }
  return motions;
}

// Presses the keys |held| before |motions| and releases them after.
Made WhileHolding(const std::string& held, Motions motions) {
  if (held.empty()) {
    return motions;
  }
  const auto chord = ParseKeys(held);
  if (!chord || ModifierOf(chord->key) == 0) {
    return Bad("cannot hold \"" + held + "\"");
  }
  Motions all = Press(*chord, KeyStroke::kDown);
  std::move(motions.begin(), motions.end(), std::back_inserter(all));
  Motions up = Press(*chord, KeyStroke::kUp);
  std::move(up.begin(), up.end(), std::back_inserter(all));
  return all;
}

Made Make(const ClickAt& click) {
  if (click.count < 1 || click.count > 3) {
    return Bad("a click counts 1 to 3");
  }
  Motions motions = MakeClick(click.button, click.count);
  motions.insert(motions.begin(), GoTo{click.point});
  return WhileHolding(click.held, std::move(motions));
}

PointerInput MoveTo(ViewPoint point) {
  PointerInput move;
  move.x = point.x;
  move.y = point.y;
  return move;
}

Made Make(const PointAt& point) {
  return Motions{MoveTo(point.point)};
}

Made Make(const MoveAlong& move) {
  if (move.path.empty()) {
    return Bad("the path has no points");
  }
  Motions motions;
  motions.reserve(move.path.size());
  for (const ViewPoint& point : move.path) {
    motions.emplace_back(GoTo{point});
  }
  return WhileHolding(move.held, std::move(motions));
}

Made Make(const DragFromTo& drag) {
  return WhileHolding(drag.held, MakeDrag(drag.from, drag.to, drag.button));
}

// How many turns of the wheel go as far as |way| if none goes further than
// |most|, which is 0 if that does not matter.
int TurnsFor(int way, int most) {
  return most <= 0 ? 1 : (std::abs(way) + most - 1) / most;
}

Made Make(const TurnWheel& wheel) {
  Motions motions;
  if (wheel.is_there) {
    motions.emplace_back(MoveTo(wheel.point));
  } else {
    motions.emplace_back(GoTo{wheel.point});
  }
  // In equal parts, so that it goes straight.
  const int turns = std::clamp(std::max(TurnsFor(wheel.right, wheel.most_right),
                                        TurnsFor(wheel.down, wheel.most_down)),
                               1, kMostTurns);
  const auto part = [turns](int way, int turn) {
    return static_cast<int>(int64_t{way} * (turn + 1) / turns -
                            int64_t{way} * turn / turns);
  };
  for (int turn = 0; turn < turns; ++turn) {
    motions.emplace_back(WheelInput{wheel.point.x, wheel.point.y,
                                    part(wheel.right, turn),
                                    part(wheel.down, turn), 0});
  }
  return WhileHolding(wheel.held, std::move(motions));
}

Made Make(const PressKeys& press) {
  const auto chord = ParseKeys(press.keys);
  if (!chord) {
    return Bad("no such key: \"" + press.keys + "\"");
  }
  return Press(*chord, press.stroke);
}

Made Make(const HoldButton& hold) {
  const PointerInput move = MoveTo(hold.point);
  PointerInput button = move;
  button.kind = hold.down ? PointerInput::Kind::kDown : PointerInput::Kind::kUp;
  button.button = hold.button;
  button.clicks = hold.clicks;
  return Motions{move, button};
}

Made Make(const KeyEvent& event) {
  KeyInput key = event.key;
  key.kind = event.down ? KeyInput::Kind::kDown : KeyInput::Kind::kUp;
  Motions motions = {key};
  if (event.down && event.types) {
    key.kind = KeyInput::Kind::kCharacter;
    motions.push_back(key);
  }
  return motions;
}

Made Make(const TypeText& type) {
  if (type.text.empty() || !IsInputText(type.text)) {
    return Bad("the text is empty, too long or not UTF-8");
  }
  return Motions{TextInput{type.text}};
}

}  // namespace

bool IsInputText(const std::string& text) {
  return text.size() <= kMaxInputText && IsUtf8(text);
}

std::variant<Motions, InputResult> MakeMotions(const TabInput& input) {
  return std::visit([](const auto& what) { return Make(what); }, input);
}

}  // namespace t1000
