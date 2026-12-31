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
  // Made |ago|.
  Wish Describe(bool is_complete = false,
                bool is_needed = false,
                TaskQueue::Duration ago = {}) {
    now_ += milliseconds(1);
    return need_.Described({is_complete, now_ - ago, is_needed}, now_);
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
  now_ += PageNeed::kLinger - milliseconds(3);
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

// They come in their order, but nothing else tells them apart.
TEST_F(PageNeedTest, WhatWasMadeBeforeItWasAskedToGoOnIsNotTheAnswer) {
  Pause();
  Need();
  EXPECT_EQ(Describe(true, true, milliseconds(1)), Wish::kResume)
      << "made just then: maybe the answer, but nobody can tell";
  EXPECT_TRUE(need_.is_behind());
  EXPECT_EQ(Describe(true, true, milliseconds(1)), Wish::kNone);
  EXPECT_FALSE(need_.is_behind());
}

TEST_F(PageNeedTest, AsksAgainIfNothingComes) {
  Pause();
  EXPECT_EQ(Need(), Wish::kResume);
  now_ += PageNeed::kPatience - milliseconds(1);
  EXPECT_EQ(Need(), Wish::kNone);
  now_ += milliseconds(1);
  EXPECT_EQ(Need(), Wish::kResume);
  EXPECT_EQ(Need(), Wish::kNone);
  EXPECT_EQ(Describe(true, true, PageNeed::kPatience), Wish::kNone)
      << "the answer to the first question will do";
  EXPECT_FALSE(need_.is_behind());
}

// Or a page that is always too slow could never be read.
TEST_F(PageNeedTest, GoesOnForTheSecondTryOfWhoeverGotNoAnswer) {
  Pause();
  Need();
  now_ += std::chrono::seconds(5);
  need_.GotNoAnswer(now_);
  now_ += std::chrono::seconds(3);
  EXPECT_EQ(Describe(true), Wish::kNone);
  now_ += PageNeed::kSecondTry - std::chrono::seconds(4);
  EXPECT_EQ(Describe(), Wish::kNone);
  EXPECT_EQ(Need(), Wish::kNone);
  EXPECT_FALSE(need_.is_behind()) << "it can be read at once";
  now_ += std::chrono::seconds(2);
  EXPECT_EQ(Describe(), Wish::kPause);
}

TEST_F(PageNeedTest, DoesNotPauseWhatTellsNoTime) {
  Need();
  now_ += PageNeed::kLinger;
  EXPECT_EQ(need_.Described({true, std::nullopt, false}, now_),
            Wish::kTellTimes);
  EXPECT_FALSE(need_.is_behind());
  EXPECT_EQ(Describe(), Wish::kPause);
  Need();
  EXPECT_EQ(need_.Described({true, std::nullopt, true}, now_), Wish::kResume);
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
