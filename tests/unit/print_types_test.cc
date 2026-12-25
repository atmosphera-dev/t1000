// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "print_types.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>

namespace t1000 {
namespace {

using testing::PrintToString;

TEST(PrintTypesTest, PrintsNames) {
  EXPECT_EQ(PrintToString(OpenSessionError::kFailed), "kFailed");
  EXPECT_EQ(PrintToString(OpenTabError::kBadSize), "kBadSize");
  EXPECT_EQ(PrintToString(NavigationOutcome::kCrashed), "kCrashed");
  EXPECT_EQ(PrintToString(LifeState::kClosing), "kClosing");
  EXPECT_EQ(PrintToString(EndReason::kIdle), "kIdle");
  EXPECT_EQ(PrintToString(SessionEvent::Kind::kTabEnded), "kTabEnded");
  EXPECT_EQ(PrintToString(std::optional(OpenSessionError::kFailed)),
            "(kFailed)");
}

TEST(PrintTypesTest, AWrongOutcomeShowsTheWholeResult) {
  NavigationResult result;
  result.outcome = NavigationOutcome::kNetworkError;
  result.status = -3;
  result.document = 2;
  result.title = "Title";
  EXPECT_TRUE(EndedAs(result, NavigationOutcome::kNetworkError));
  const testing::AssertionResult wrong =
      EndedAs(result, NavigationOutcome::kLoaded);
  EXPECT_FALSE(wrong);
  EXPECT_STREQ(wrong.message(),
               "expected kLoaded, got kNetworkError, status -3, document 2, "
               "title \"Title\"");
}

}  // namespace
}  // namespace t1000
