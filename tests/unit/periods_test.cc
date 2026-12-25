// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/periods.h"

#include <gtest/gtest.h>

namespace t1000 {
namespace {

TEST(PeriodsTest, OneWithoutABlindfoldIsForEverybody) {
  const Caller agent{"claude", CallerKind::kAgent};
  const Caller person{"Ann", CallerKind::kPerson};
  for (const Periods& open : {Periods{0, 0}, Periods{2, 2}}) {
    EXPECT_FALSE(IsPrivate(open));
    EXPECT_TRUE(MayFind(agent, open));
    EXPECT_EQ(PeriodToTell(open, 4), 4u);
  }
  // All of it, the end, the start, or the middle was under a blindfold.
  for (const Periods& hidden :
       {Periods{1, 1}, Periods{0, 1}, Periods{1, 2}, Periods{0, 2}}) {
    EXPECT_TRUE(IsPrivate(hidden));
    EXPECT_FALSE(MayFind(agent, hidden));
    EXPECT_TRUE(MayFind(person, hidden));
    EXPECT_NE(PeriodToTell(hidden, 4), 4u);
  }
}

}  // namespace
}  // namespace t1000
