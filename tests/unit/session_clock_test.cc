// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/session_clock.h"

#include <gtest/gtest.h>

namespace t1000 {
namespace {

TEST(SessionClockTest, KnowsNoTimeBeforeTheClocksWereCompared) {
  EXPECT_FALSE(SessionClock().ToMachineTime(5));
}

TEST(SessionClockTest, GivesTheEarliestTimeItCanHaveBeen) {
  SessionClock clock;
  clock.Set(-1000, 20);
  EXPECT_EQ(clock.ToMachineTime(5), 5 + 1000 - 20);
}

TEST(SessionClockTest, KeepsTheComparisonThatSaysTheMost) {
  SessionClock clock;
  clock.Set(100, 20);
  clock.Set(90, 5);
  clock.Set(110, 30);
  EXPECT_EQ(clock.ToMachineTime(1000), 1000 - 90 - 5);
}

}  // namespace
}  // namespace t1000
