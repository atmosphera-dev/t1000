// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/alloy_input.h"

#include <gtest/gtest.h>

namespace t1000 {
namespace {

void ExpectPoint(const SurfacePoint& point, uint64_t surface, int x, int y) {
  EXPECT_EQ(point.surface, surface);
  EXPECT_EQ(point.x, x);
  EXPECT_EQ(point.y, y);
}

TEST(AlloyInputTest, FindsTheOpenListUnderAPoint) {
  const ViewRect list{100, 200, 50, 30};
  ExpectPoint(OnSurface(std::nullopt, 110, 210), 0, 110, 210);
  ExpectPoint(OnSurface(list, 99, 210), 0, 99, 210);
  ExpectPoint(OnSurface(list, 100, 200), 1, 0, 0);
  ExpectPoint(OnSurface(list, 149, 229), 1, 49, 29);
  ExpectPoint(OnSurface(list, 150, 229), 0, 150, 229);
  ExpectPoint(OnSurface(list, 149, 230), 0, 149, 230);
}

}  // namespace
}  // namespace t1000
