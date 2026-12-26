// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/blindfold_times.h"

#include <gtest/gtest.h>

namespace t1000 {
namespace {

TEST(BlindfoldTimesTest, CoversWhatHappenedMeanwhile) {
  BlindfoldTimes times;
  EXPECT_FALSE(times.Cover(50000));
  EXPECT_FALSE(times.Cover(0));
  times.Begin(100000);
  EXPECT_FALSE(times.Cover(98000));
  EXPECT_TRUE(times.Cover(100000));
  EXPECT_TRUE(times.Cover(900000)) << "it is still on";
  times.End(200000);
  EXPECT_TRUE(times.Cover(150000));
  EXPECT_FALSE(times.Cover(98000));
  EXPECT_FALSE(times.Cover(202000));
}

TEST(BlindfoldTimesTest, IsCarefulNearItsEdgesAndWithoutATime) {
  BlindfoldTimes times;
  times.Begin(100000);
  times.End(200000);
  EXPECT_TRUE(times.Cover(99980));
  EXPECT_TRUE(times.Cover(200020));
  EXPECT_TRUE(times.Cover(0));
}

TEST(BlindfoldTimesTest, OverlapsWhatGoesOnMeanwhile) {
  BlindfoldTimes times;
  times.Begin(100000);
  EXPECT_FALSE(times.Overlap(1000, 90000));
  EXPECT_TRUE(times.Overlap(1000, 110000));
  times.End(200000);
  EXPECT_TRUE(times.Overlap(1000, 300000)) << "all of it";
  EXPECT_TRUE(times.Overlap(120000, 130000)) << "a part of it";
  EXPECT_TRUE(times.Overlap(150000, 300000));
  EXPECT_FALSE(times.Overlap(210000, 300000));
}

TEST(BlindfoldTimesTest, KeepsAllOfThem) {
  BlindfoldTimes times;
  times.End(5000);  // There was none.
  times.Begin(100000);
  times.Begin(150000);  // It is on already.
  times.End(200000);
  times.Begin(300000);
  times.End(400000);
  EXPECT_FALSE(times.Cover(5000));
  EXPECT_TRUE(times.Cover(120000));
  EXPECT_FALSE(times.Cover(250000));
  EXPECT_TRUE(times.Cover(350000));
}

}  // namespace
}  // namespace t1000
