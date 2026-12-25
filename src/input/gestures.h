// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_INPUT_GESTURES_H_
#define T1000_INPUT_GESTURES_H_

#include <vector>

#include "engine/input.h"

namespace t1000 {

// In CSS pixels from the upper left corner of the view.
struct ViewPoint {
  int x = 0;
  int y = 0;
};

// What a mouse sends. All of these move the pointer to the place first, as a
// person does.

std::vector<Input> MakeClick(ViewPoint point, MouseButton button, int count);

// Goes there in several steps, because pages follow the moves.
std::vector<Input> MakeDrag(ViewPoint from, ViewPoint to, MouseButton button);

std::vector<Input> MakeWheel(ViewPoint point, int right, int down);

}  // namespace t1000

#endif  // T1000_INPUT_GESTURES_H_
