// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/page_need.h"

#include <gtest/gtest.h>

namespace t1000 {
namespace {

using Wish = PageNeed::Wish;
using std::chrono::milliseconds;

class PageNeedTest : public testing::Test {
 protected:
  Wish Need() { return need_.Needed(now_); }
  Wish Describe(bool is_complete = false, bool is_needed = false) {
    return need_.Described(is_complete, is_needed, now_);
  }
  void Pause() {
    Need();
    now_ += PageNeed::kLinger;
    ASSERT_EQ(Describe(), Wish::kPause);
  }

  TaskQueue::TimePoint now_{std::chrono::hours(1)};
  PageNeed need_;
};

TEST_F(PageNeedTest, PausesWhenThePageChangesForNobody) {
  EXPECT_EQ(Describe(true), Wish::kNone) << "somebody has just opened it";
  now_ += PageNeed::kLinger - milliseconds(1);
  EXPECT_EQ(Describe(), Wish::kNone);
  EXPECT_FALSE(need_.is_behind());
  now_ += milliseconds(1);
  EXPECT_EQ(Describe(), Wish::kPause);
  EXPECT_TRUE(need_.is_behind());
  EXPECT_EQ(Describe(), Wish::kNone) << "one that was on its way";
}

TEST_F(PageNeedTest, APageThatStandsStillGoesOn) {
  Describe(true);
  now_ += std::chrono::hours(5);
  EXPECT_EQ(Need(), Wish::kNone);
  EXPECT_FALSE(need_.is_behind()) << "it can be read at once";
}

TEST_F(PageNeedTest, WhoeverWaitsKeepsItGoing) {
  Describe(true);
  for (int i = 0; i < 10; ++i) {
    now_ += PageNeed::kLinger;
    EXPECT_EQ(Describe(false, true), Wish::kNone);
  }
  EXPECT_EQ(Describe(), Wish::kNone) << "that was a moment ago";
  now_ += PageNeed::kLinger;
  EXPECT_EQ(Describe(), Wish::kPause);
}

TEST_F(PageNeedTest, GoesOnWithACompleteDescription) {
  Pause();
  EXPECT_EQ(Need(), Wish::kResume);
  EXPECT_TRUE(need_.is_behind());
  EXPECT_EQ(Need(), Wish::kNone) << "asked once";
  Describe();
  EXPECT_TRUE(need_.is_behind()) << "a change does not tell the rest";
  Describe(true);
  EXPECT_FALSE(need_.is_behind());
}

TEST_F(PageNeedTest, OneThatIsOnItsWayDoesNotEndThePause) {
  Pause();
  EXPECT_EQ(Describe(true), Wish::kNone);
  EXPECT_TRUE(need_.is_behind());
}

// Nobody waited until it came, so it is not needed when it does.
TEST_F(PageNeedTest, PausesAgainIfTheDescriptionComesTooLate) {
  Pause();
  Need();
  now_ += PageNeed::kLinger;
  EXPECT_EQ(Describe(true), Wish::kPause);
  EXPECT_EQ(Need(), Wish::kResume);
}

}  // namespace
}  // namespace t1000
