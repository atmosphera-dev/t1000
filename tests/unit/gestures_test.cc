// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/gestures.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "print_input.h"

namespace t1000 {
namespace {

using Texts = std::vector<std::string>;

TEST(GesturesTest, TheButtonStaysDownForAMoment) {
  EXPECT_EQ(Describe(MakeClick(MouseButton::kRight, 1)),
            (Texts{"rest", "down right x1", "rest", "up right x1"}));
}

TEST(GesturesTest, ADoubleClickCountsItsClicks) {
  EXPECT_EQ(Describe(MakeClick(MouseButton::kLeft, 2)),
            (Texts{"rest", "down left x1", "rest", "up left x1", "rest",
                   "down left x2", "rest", "up left x2"}));
  EXPECT_TRUE(MakeClick(MouseButton::kLeft, 0).empty());
}

TEST(GesturesTest, ADragRestsAtBothEnds) {
  const Motions drag = MakeDrag({0, 100}, {4, 100}, MouseButton::kLeft);
  EXPECT_EQ(Describe(drag), (Texts{"go to 0,100", "down left x1", "rest",
                                   "go to 4,100", "rest", "up left x1"}));
  EXPECT_EQ(std::get<GoTo>(drag[3]).least_steps, 10);
}

}  // namespace
}  // namespace t1000
