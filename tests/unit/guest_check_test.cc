// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "check/guest_check.h"

#include <gtest/gtest.h>

namespace t1000 {
namespace {

TEST(RunGuestCheckTest, StartsNothingWithTheWrongAlloyBuild) {
  GuestCheckOptions options;
  options.url = "http://localhost/";
  const GuestCheckResult result =
      RunGuestCheck(options, MakeAbiStatus("aaa", "bbb"), {}, {});
  ASSERT_TRUE(result.failure);
  EXPECT_EQ(result.failure->reason, FailureReason::kWrongAlloyBuild);
  EXPECT_FALSE(result.session.started);
  EXPECT_FALSE(result.protection);
  ASSERT_TRUE(result.navigation);
  EXPECT_EQ(result.navigation->url, options.url);
}

TEST(ReadLandlockAbiTest, NeverReportsAnErrorCode) {
  EXPECT_GE(ReadLandlockAbi(), 0);
}

}  // namespace
}  // namespace t1000
