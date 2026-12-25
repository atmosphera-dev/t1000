// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/gestures.h"

namespace t1000 {
namespace {

PointerInput Pointer(PointerInput::Kind kind,
                     ViewPoint point,
                     MouseButton button = MouseButton::kLeft,
                     int clicks = 1) {
  return {kind, point.x, point.y, button, clicks, 0};
}

}  // namespace

std::vector<Input> MakeClick(ViewPoint point, MouseButton button, int count) {
  std::vector<Input> inputs = {Pointer(PointerInput::Kind::kMove, point)};
  for (int click = 1; click <= count; ++click) {
    inputs.push_back(Pointer(PointerInput::Kind::kDown, point, button, click));
    inputs.push_back(Pointer(PointerInput::Kind::kUp, point, button, click));
  }
  return inputs;
}

std::vector<Input> MakeDrag(ViewPoint from, ViewPoint to, MouseButton button) {
  constexpr int kSteps = 10;
  std::vector<Input> inputs = {
      Pointer(PointerInput::Kind::kMove, from),
      Pointer(PointerInput::Kind::kDown, from, button)};
  for (int64_t step = 1; step <= kSteps; ++step) {
    const auto between = [&](int64_t a, int64_t b) {
      return static_cast<int>(a + (b - a) * step / kSteps);
    };
    inputs.push_back(Pointer(PointerInput::Kind::kMove,
                             {between(from.x, to.x), between(from.y, to.y)}));
  }
  inputs.push_back(Pointer(PointerInput::Kind::kUp, to, button));
  return inputs;
}

std::vector<Input> MakeWheel(ViewPoint point, int right, int down) {
  return {Pointer(PointerInput::Kind::kMove, point),
          WheelInput{point.x, point.y, right, down, 0}};
}

}  // namespace t1000
