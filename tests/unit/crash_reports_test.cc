// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/crash_reports.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <utility>

namespace t1000 {
namespace {

using Source = CrashReports::Source;

class CrashReportsTest : public testing::Test {
 protected:
  // The ID it gets, and whether it is news.
  std::pair<uint64_t, bool> Report(Source source, uint64_t new_id) {
    const CrashReports::Crash crash = reports_.Report(source, new_id);
    return {crash.id, crash.is_new};
  }

  CrashReports reports_;
};

TEST_F(CrashReportsTest, TwoReportsOfOneCrashAreOne) {
  EXPECT_EQ(Report(Source::kLoad, 1), std::pair(uint64_t{1}, true));
  EXPECT_EQ(Report(Source::kTools, 2), std::pair(uint64_t{1}, false));
  EXPECT_EQ(Report(Source::kTools, 3), std::pair(uint64_t{3}, true));
  EXPECT_EQ(Report(Source::kLoad, 4), std::pair(uint64_t{3}, false));
}

TEST_F(CrashReportsTest, TheSameSourceTellsOfAnotherCrash) {
  EXPECT_EQ(Report(Source::kTools, 1), std::pair(uint64_t{1}, true));
  EXPECT_EQ(Report(Source::kTools, 2), std::pair(uint64_t{2}, true));
  EXPECT_EQ(Report(Source::kLoad, 3), std::pair(uint64_t{2}, false));
}

TEST_F(CrashReportsTest, APageThatIsBackHasNotCrashed) {
  EXPECT_TRUE(Report(Source::kTools, 1).second);
  reports_.Forget();
  EXPECT_EQ(Report(Source::kLoad, 2), std::pair(uint64_t{2}, true));
}

}  // namespace
}  // namespace t1000
