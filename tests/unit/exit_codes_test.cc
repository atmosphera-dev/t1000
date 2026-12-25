// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "cli/exit_codes.h"

#include <gtest/gtest.h>

#include "check/result.h"

namespace t1000 {
namespace {

TEST(ExitCodeForTest, FollowsTheFailure) {
  GuestCheckResult result;
  EXPECT_EQ(ExitCodeFor(result), 0);
  result.failure = Failure{FailureReason::kHttpError, "404"};
  EXPECT_EQ(ExitCodeFor(result), 1);
  result.failure = Failure{FailureReason::kTimeout, "late"};
  EXPECT_EQ(ExitCodeFor(result), 1);
  result.failure = Failure{FailureReason::kWrongAlloyBuild, "hashes"};
  EXPECT_EQ(ExitCodeFor(result), 3);
}

}  // namespace
}  // namespace t1000
