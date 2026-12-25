// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_ALLOY_INPUT_H_
#define T1000_ENGINE_ALLOY_INPUT_H_

#include <cstdint>
#include <optional>
#include <string>

#include "engine/engine.h"
#include "engine/input.h"
#include "include/alloy/alloy_guest_session.h"

namespace t1000 {

struct InputTarget {
  std::string source;  // Who sends it. Not empty.
  uint64_t document = 0;
  uint64_t geometry = 0;
  std::optional<ViewRect> drop_down;  // Where a list is open.
};

// The number of the receipt, or 0 if Alloy did not take it.
uint64_t SendAlloyInput(AlloyGuestView& view,
                        const InputTarget& target,
                        const Input& input);

// For Alloy, an open drop-down list is a surface of its own.
struct SurfacePoint {
  uint64_t surface = 0;
  int x = 0;
  int y = 0;
};
SurfacePoint OnSurface(const std::optional<ViewRect>& drop_down, int x, int y);

}  // namespace t1000

#endif  // T1000_ENGINE_ALLOY_INPUT_H_
