// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "renderer_crash.h"

#include <gtest/gtest.h>

#include <vector>

#include "print_types.h"

namespace t1000 {
namespace {

using Outcomes = std::vector<NavigationOutcome>;

TEST(OutcomesAtRendererCrashTest, AllowsAbortedOnlyWithAlloy010) {
  EXPECT_EQ(
      OutcomesAtRendererCrash(kAlloy010ApiHash, false),
      (Outcomes{NavigationOutcome::kCrashed, NavigationOutcome::kAborted}));
  EXPECT_EQ(OutcomesAtRendererCrash("another", false),
            Outcomes{NavigationOutcome::kCrashed});
}

TEST(OutcomesAtRendererCrashTest, AllowsLoadedOnlyWhereTheTestSaysSo) {
  EXPECT_EQ(
      OutcomesAtRendererCrash("another", true),
      (Outcomes{NavigationOutcome::kCrashed, NavigationOutcome::kLoaded}));
}

}  // namespace
}  // namespace t1000
