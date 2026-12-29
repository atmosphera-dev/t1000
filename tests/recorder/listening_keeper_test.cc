// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "listening_keeper.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace t1000::recorder {
namespace {

using Lines = std::vector<std::string>;
constexpr int64_t kSecond = 1'000'000;

class RecorderListeningKeeperTest : public testing::Test {
 protected:
  // "TIME TAB on", "TIME TAB off" or "TIME TAB ended".
  Lines Written() { return std::exchange(written_, {}); }

  // What a reader makes of all that was written.
  std::vector<Gap> Read() const { return log_.Gaps(); }

  Lines written_;
  ListeningLog log_;
  ListeningKeeper keeper_{[this](int64_t time_us, const Json& entry) {
    log_.Add(time_us, entry);
    written_.push_back(std::to_string(time_us) + " " +
                       entry["tab"].get<std::string>() +
                       (entry.contains("ended") ? " ended"
                        : entry["on"] == true   ? " on"
                                                : " off"));
  }};
};

TEST_F(RecorderListeningKeeperTest, SaysNothingAsLongAsAllIsHeard) {
  keeper_.Follow("t-1", 100);
  keeper_.Set("t-1", 200, true);
  keeper_.CheckAnswers(100 * kSecond);
  keeper_.Pause(300);
  keeper_.Resume(400);
  keeper_.Close("t-1", 450);
  keeper_.Set("t-1", 500, false);
  keeper_.End("t-1", 600);
  keeper_.Set("t-1", 700, false);
  EXPECT_EQ(Written(), Lines{});
  EXPECT_EQ(keeper_.Finish(800), std::vector<Gap>{});
}

TEST_F(RecorderListeningKeeperTest, TellsWhenListeningFailsAndBeginsAgain) {
  keeper_.Follow("t-1", 100);
  keeper_.Follow("t-2", 100);
  keeper_.Set("t-1", 200, false);
  keeper_.Set("t-2", 200, true);
  keeper_.Set("t-1", 250, false);
  keeper_.Set("t-1", 300, true);
  keeper_.Set("t-2", 400, false);
  EXPECT_EQ(Written(), (Lines{"100 t-1 off", "300 t-1 on", "400 t-2 off"}));
  const std::vector<Gap> gaps = {{"t-1", 100, 300}, {"t-2", 400, 900}};
  EXPECT_EQ(keeper_.Finish(900), gaps);
  EXPECT_EQ(Written(), Lines{"900 t-2 ended"});
  EXPECT_EQ(Read(), gaps);
}

TEST_F(RecorderListeningKeeperTest, DoesNotTakeSilenceForAnAnswer) {
  keeper_.Follow("t-1", 50);
  keeper_.HasPage("t-1", 100);
  keeper_.HasPage("t-1", 200);
  keeper_.CheckAnswers(kSecond);
  EXPECT_EQ(Written(), Lines{}) << "it may still come";
  keeper_.CheckAnswers(2 * kSecond);
  keeper_.CheckAnswers(3 * kSecond);
  EXPECT_EQ(Written(), Lines{"100 t-1 off"});
  // It was heard all the time.
  keeper_.Set("t-1", 4 * kSecond, true);
  EXPECT_EQ(Written(), Lines{"100 t-1 on"});
  EXPECT_EQ(Read(), std::vector<Gap>{});
  keeper_.Follow("t-2", 5 * kSecond);
  keeper_.HasPage("t-2", 5 * kSecond);
  EXPECT_EQ(keeper_.Finish(5 * kSecond + 7),
            (std::vector<Gap>{{"t-2", 5 * kSecond, 5 * kSecond + 7}}));
  EXPECT_EQ(Read().size(), 1u);
}

// Nobody may tell of the end of one that could not even be followed.
TEST_F(RecorderListeningKeeperTest, AGapEndsWithTheTab) {
  keeper_.Follow("t-1", 100);
  keeper_.Set("t-1", 100, false);
  keeper_.Close("t-1", 300);
  EXPECT_EQ(keeper_.Finish(900), (std::vector<Gap>{{"t-1", 100, 300}}));
  EXPECT_EQ(Read(), (std::vector<Gap>{{"t-1", 100, 300}}));
}

// The history takes nothing for that time, also when it is over.
TEST_F(RecorderListeningKeeperTest,
       AGapEndsBeforeTheBlindfoldInWhichTheTabDid) {
  keeper_.Follow("t-1", 100);
  keeper_.Set("t-1", 100, false);
  keeper_.Pause(200);
  keeper_.Close("t-1", 245);
  keeper_.Resume(300);
  EXPECT_EQ(keeper_.Finish(900), (std::vector<Gap>{{"t-1", 100, 199}}));
  EXPECT_EQ(Written(), (Lines{"100 t-1 off", "199 t-1 ended"}));
  // The end was told late.
  keeper_.Follow("t-2", 1000);
  keeper_.Set("t-2", 1000, false);
  keeper_.Close("t-2", 1100);
  keeper_.Set("t-2", 1200, true);
  EXPECT_EQ(keeper_.Finish(1300), (std::vector<Gap>{{"t-2", 1000, 1100}}));
}

TEST_F(RecorderListeningKeeperTest, AnEmptyTabHasNothingToHear) {
  keeper_.Follow("t-1", 100);
  keeper_.CheckAnswers(100 * kSecond);
  EXPECT_EQ(keeper_.Finish(200 * kSecond), std::vector<Gap>{});
  EXPECT_EQ(Written(), Lines{});
}

TEST_F(RecorderListeningKeeperTest, TellsNothingOfTheTimeUnderABlindfold) {
  keeper_.Follow("t-1", 100);
  keeper_.Follow("t-2", 100);
  keeper_.Follow("t-3", 100);
  for (const char* const tab : {"t-1", "t-2", "t-3"}) {
    keeper_.Set(tab, 150, true);
  }
  keeper_.Set("t-3", 160, false);
  keeper_.Pause(200);
  keeper_.Follow("t-4", 210);
  keeper_.HasPage("t-4", 211);
  keeper_.Set("t-1", 220, false);
  keeper_.Set("t-1", 230, true);
  keeper_.Set("t-2", 240, false);
  keeper_.Close("t-3", 245);
  keeper_.End("t-3", 250);
  EXPECT_EQ(Written(), (Lines{"160 t-3 off", "199 t-3 ended"}));
  keeper_.Resume(300);
  EXPECT_EQ(Written(), Lines{"300 t-2 off"});
  // These come late. The first is from before, the other from under it.
  keeper_.Set("t-1", 190, false);
  keeper_.Set("t-1", 260, true);
  EXPECT_EQ(Written(), (Lines{"190 t-1 off", "300 t-1 on"}));
  EXPECT_EQ(keeper_.Finish(400), (std::vector<Gap>{{"t-3", 160, 199},
                                                   {"t-1", 190, 300},
                                                   {"t-2", 300, 400},
                                                   {"t-4", 300, 400}}));
}

TEST(RecorderDescribeGapTest, SaysFromWhenToWhen) {
  EXPECT_EQ(DescribeGap({"t-1", 2'500'000, 4'000'000}, kSecond),
            "T1000 did not hear tab t-1 from 1.5 s to 3.0 s");
  EXPECT_EQ(DescribeGap({"t-1", 2'500'000, {}}, kSecond),
            "T1000 did not hear tab t-1 from 1.5 s on");
}

}  // namespace
}  // namespace t1000::recorder
