// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "print_types.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>

#include "print_input.h"

namespace t1000 {
namespace {

using testing::PrintToString;

TEST(PrintTypesTest, PrintsNames) {
  EXPECT_EQ(PrintToString(OpenSessionError::kFailed), "kFailed");
  EXPECT_EQ(PrintToString(OpenTabError::kBadSize), "kBadSize");
  EXPECT_EQ(PrintToString(NavigationOutcome::kCrashed), "kCrashed");
  EXPECT_EQ(PrintToString(LifeState::kClosing), "kClosing");
  EXPECT_EQ(PrintToString(PageError::kNavigatedReference),
            "kNavigatedReference");
  EXPECT_EQ(PrintToString(PageError::kHistoryReference), "kHistoryReference");
  EXPECT_EQ(PrintToString(PageError::kForwardReference), "kForwardReference");
  EXPECT_EQ(PrintToString(PageError::kReloadedReference), "kReloadedReference");
  EXPECT_EQ(PrintToString(InputError::kNavigatedReference),
            "kNavigatedReference");
  EXPECT_EQ(PrintToString(InputError::kHistoryReference), "kHistoryReference");
  EXPECT_EQ(PrintToString(InputError::kForwardReference), "kForwardReference");
  EXPECT_EQ(PrintToString(InputError::kReloadedReference),
            "kReloadedReference");
  EXPECT_EQ(PrintToString(EndReason::kIdle), "kIdle");
  EXPECT_EQ(PrintToString(SessionEvent::Kind::kTabEnded), "kTabEnded");
  EXPECT_EQ(PrintToString(std::optional(OpenSessionError::kFailed)),
            "(kFailed)");
}

TEST(PrintTypesTest, AWrongOutcomeShowsTheWholeResult) {
  NavigationResult result;
  result.outcome = NavigationOutcome::kAborted;
  result.status = -3;
  result.document = 2;
  result.title = "Title";
  EXPECT_TRUE(EndedAs(result, NavigationOutcome::kAborted));
  const testing::AssertionResult wrong =
      EndedAs(result, NavigationOutcome::kLoaded);
  EXPECT_FALSE(wrong);
  EXPECT_TRUE(EndedAsOneOf(
      result, {NavigationOutcome::kLoaded, NavigationOutcome::kAborted}));
  EXPECT_STREQ(wrong.message(),
               "expected { kLoaded }, got kAborted, status -3, document 2, "
               "title \"Title\"");
}

}  // namespace
}  // namespace t1000
