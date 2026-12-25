// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/gestures.h"

#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <vector>

#include "print_input.h"

namespace t1000 {
namespace {

using Texts = std::vector<std::string>;

TEST(GesturesTest, AClickMovesThereFirst) {
  EXPECT_EQ(Describe(MakeClick({3, 4}, MouseButton::kRight, 1)),
            (Texts{"move 3,4", "down 3,4 right x1", "up 3,4 right x1"}));
}

TEST(GesturesTest, ADoubleClickCountsItsClicks) {
  EXPECT_EQ(Describe(MakeClick({3, 4}, MouseButton::kLeft, 2)),
            (Texts{"move 3,4", "down 3,4 left x1", "up 3,4 left x1",
                   "down 3,4 left x2", "up 3,4 left x2"}));
  EXPECT_EQ(MakeClick({3, 4}, MouseButton::kLeft, 0).size(), 1u);
}

TEST(GesturesTest, ADragGoesThereInSteps) {
  const Texts texts =
      Describe(MakeDrag({0, 100}, {100, 50}, MouseButton::kLeft));
  ASSERT_EQ(texts.size(), 13u);
  EXPECT_EQ(texts[0], "move 0,100");
  EXPECT_EQ(texts[1], "down 0,100 left x1");
  EXPECT_EQ(texts[2], "move 10,95");
  EXPECT_EQ(texts[11], "move 100,50");
  EXPECT_EQ(texts[12], "up 100,50 left x1");
}

TEST(GesturesTest, ADragMayGoAnyDistance) {
  constexpr int kFar = std::numeric_limits<int>::max();
  const Texts texts =
      Describe(MakeDrag({-kFar, 0}, {kFar, 0}, MouseButton::kLeft));
  EXPECT_EQ(texts[11], "move " + std::to_string(kFar) + ",0");
}

TEST(GesturesTest, TheWheelTurnsAtAPlace) {
  EXPECT_EQ(Describe(MakeWheel({3, 4}, 5, -6)),
            (Texts{"move 3,4", "wheel 3,4 by 5,-6"}));
}

}  // namespace
}  // namespace t1000
