// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "feed/settled.h"

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <optional>
#include <vector>

#include "fake_clock.h"

namespace t1000 {
namespace {

using std::chrono::milliseconds;

class WhenSettledTest : public testing::Test {
 protected:
  void Start() {
    WhenSettled(queue_, feed_, {milliseconds(500), milliseconds(5000)},
                [this](std::optional<FeedPicture> picture) {
                  done_.push_back(picture ? picture->page->info().sequence : 0);
                });
    queue_->RunDue();
  }

  void Bring(uint64_t sequence) {
    PictureInfo info;
    info.generation = generation_;
    info.sequence = sequence;
    info.width = 1;
    info.height = 1;
    info.stride = 4;
    feed_->OnPicture(info, [](uint8_t*, size_t) { return true; });
    queue_->RunDue();
  }

  void Pass(milliseconds duration) {
    clock_.Advance(duration);
    queue_->RunDue();
  }

  using Sequences = std::vector<uint64_t>;

  FakeClock clock_;
  std::shared_ptr<TaskQueue> queue_ =
      std::make_shared<TaskQueue>(clock_.AsClock());
  std::shared_ptr<TabFeed> feed_ = std::make_shared<TabFeed>("t-1");
  uint64_t generation_ = 1;
  Sequences done_;
};

TEST_F(WhenSettledTest, TakesThePictureOfAStillPageAfterAMoment) {
  Bring(1);
  Start();
  Pass(milliseconds(499));
  EXPECT_TRUE(done_.empty());
  Pass(milliseconds(1));
  EXPECT_EQ(done_, Sequences{1});
  Bring(2);
  Pass(milliseconds(10000));
  EXPECT_EQ(done_, Sequences{1}) << "called once";
  EXPECT_EQ(feed_.use_count(), 1) << "nothing is left";
}

TEST_F(WhenSettledTest, EveryNewPictureStartsTheWaitAgain) {
  Start();
  for (uint64_t sequence = 1; sequence <= 5; ++sequence) {
    Bring(sequence);
    Pass(milliseconds(400));
  }
  EXPECT_TRUE(done_.empty());
  Pass(milliseconds(100));
  EXPECT_EQ(done_, Sequences{5});
}

TEST_F(WhenSettledTest, DoesNotWaitForeverForAPageThatMoves) {
  Start();
  for (uint64_t sequence = 1; sequence <= 60; ++sequence) {
    Bring(sequence);
    Pass(milliseconds(100));
  }
  EXPECT_EQ(done_, Sequences{50});
}

TEST_F(WhenSettledTest, WaitsForTheFirstPicture) {
  Start();
  Pass(milliseconds(20000));
  EXPECT_TRUE(done_.empty());
  Bring(1);
  EXPECT_EQ(done_, Sequences{1});
}

TEST_F(WhenSettledTest, TakesNoStalePicture) {
  Bring(1);
  Start();
  feed_->OnGeometry(++generation_, {1, 1});
  Pass(milliseconds(500));
  EXPECT_TRUE(done_.empty());
  Bring(2);
  Pass(milliseconds(500));
  EXPECT_EQ(done_, Sequences{2});
}

TEST_F(WhenSettledTest, SettlesOnTheNewPageAfterTheOldOne) {
  Bring(1);
  feed_->OnGeometry(++generation_, {1, 1});
  Start();
  Pass(milliseconds(600));
  Bring(2);
  Pass(milliseconds(50));
  Bring(3);
  Pass(milliseconds(499));
  EXPECT_TRUE(done_.empty()) << "the new page is still at it";
  Pass(milliseconds(1));
  EXPECT_EQ(done_, Sequences{3});
}

TEST_F(WhenSettledTest, TakesTheFirstPictureOfANewPageThatIsLate) {
  Bring(1);
  feed_->OnGeometry(++generation_, {1, 1});
  Start();
  Pass(milliseconds(5000));
  EXPECT_TRUE(done_.empty());
  Bring(2);
  EXPECT_EQ(done_, Sequences{2});
}

TEST_F(WhenSettledTest, EndsWithTheTab) {
  Bring(1);
  Start();
  feed_->End();
  queue_->RunDue();
  EXPECT_EQ(done_, Sequences{0});
  Pass(milliseconds(10000));
  EXPECT_EQ(done_, Sequences{0});
}

}  // namespace
}  // namespace t1000
