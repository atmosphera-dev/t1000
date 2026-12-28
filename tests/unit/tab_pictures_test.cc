// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/tab_pictures.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "session_command_test.h"

namespace t1000 {
namespace {

using std::chrono::milliseconds;

class TabPicturesTest : public SessionCommandTest {
 protected:
  // The session's clock is ahead by this, exactly.
  static constexpr int64_t kAhead = 7'000'000;

  void SetUp() override {
    OpenTab();
    clock_->Set(kAhead, 0);
    // So that no time is 0.
    Pass(milliseconds(1000));
  }

  std::shared_ptr<PictureFollower> Follow() {
    auto follower = std::make_shared<PictureFollower>(
        source_, tab_, [this](const PictureNotice& notice) {
          static const char* const kNames[] = {"new", "size", "hidden", "shown",
                                               "end"};
          told_ += kNames[static_cast<int>(notice.kind)];
          if (notice.kind == PictureNotice::Kind::kResized) {
            told_ += std::to_string(notice.width) + "x" +
                     std::to_string(notice.height);
          }
          told_ += " ";
          last_ = notice;
          on_notice_();
        });
    follower->Start();
    Run();
    return follower;
  }

  int64_t Now() const {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               services.core->Now().time_since_epoch())
        .count();
  }

  // The tab shows a picture that was drawn |ago|. It arrives now.
  void Show(milliseconds ago = milliseconds(0),
            Surface surface = Surface::kPage,
            int width = 4) {
    PictureInfo info;
    info.surface = surface;
    info.document = 1;
    info.sequence = ++sequence_;
    info.capture_time_us = static_cast<uint64_t>(
        Now() + kAhead -
        std::chrono::duration_cast<std::chrono::microseconds>(ago).count());
    info.begin_time_us = info.capture_time_us - drawing_us_;
    info.clock = clock_;
    info.width = width;
    info.height = 2;
    info.stride = static_cast<size_t>(width) * 4;
    engine->sessions[0]->streams[0]->OnPicture(
        info, [](uint8_t* pixels, size_t size) {
          std::fill_n(pixels, size, uint8_t{1});
          return true;
        });
    Run();
  }

  std::string Told() { return std::exchange(told_, ""); }

  size_t TimesAskedToDraw() const {
    const auto& calls = engine->sessions[0]->calls;
    return static_cast<size_t>(
        std::count(calls.begin(), calls.end(), "describe again"));
  }

  std::shared_ptr<SessionClock> clock_ = std::make_shared<SessionClock>();
  const std::shared_ptr<PictureSource> source_ = MakePictureSource(services);
  uint64_t sequence_ = 0;
  uint64_t drawing_us_ = 0;  // It takes this long.
  std::string told_;
  PictureNotice last_;
  std::function<void()> on_notice_ = [] {};
};

TEST_F(TabPicturesTest, TellsOnceAndGivesTheNewest) {
  Show(milliseconds(300));
  const auto follower = Follow();
  EXPECT_EQ(Told(), "size4x2 new ");
  EXPECT_EQ(last_.time_us, Now() - 300'000);
  Show();
  Pass(milliseconds(10));
  Show(milliseconds(2));
  EXPECT_EQ(Told(), "");
  const auto taken = follower->Take();
  ASSERT_TRUE(taken);
  EXPECT_EQ(taken->picture.page->info().sequence, 3U);
  EXPECT_EQ(taken->time_us, Now() - 2000);
  EXPECT_FALSE(follower->Take());
  Show();
  EXPECT_EQ(Told(), "new ");
}

// The plugin may be faster than the thread that tells it.
TEST_F(TabPicturesTest, HasNoPictureForWhoHearsOfABlindfold) {
  const auto follower = Follow();
  Show();
  Told();
  bool has_picture = true;
  on_notice_ = [&] { has_picture = follower->Take().has_value(); };
  Blindfold(true);
  EXPECT_EQ(Told(), "hidden ");
  EXPECT_FALSE(has_picture);
  on_notice_ = [] {};
}

TEST_F(TabPicturesTest, ForgetsThoseThatHaveEnded) {
  const auto stays = Follow();
  for (int i = 0; i < 3; ++i) {
    Follow()->End();
    Run();
  }
  EXPECT_EQ(source_->follower_count(), 1U);
  Told();
  Blindfold(true);
  EXPECT_EQ(Told(), "hidden ");
}

TEST_F(TabPicturesTest, TellsOfAnotherSize) {
  const auto follower = Follow();
  Show();
  follower->Take();
  Told();
  Show(milliseconds(0), Surface::kPage, 6);
  EXPECT_EQ(Told(), "size6x2 new ");
}

TEST_F(TabPicturesTest, WhoeverHearsOfAnotherSizeGetsAPictureOfIt) {
  std::vector<int> widths;
  std::shared_ptr<PictureFollower> follower;
  follower = std::make_shared<PictureFollower>(
      source_, tab_, [&](const PictureNotice& notice) {
        if (notice.kind == PictureNotice::Kind::kResized) {
          const auto taken = follower->Take();
          widths.push_back(taken ? taken->picture.page->info().width : 0);
        }
      });
  follower->Start();
  Run();
  Show();
  Show();  // Nobody takes this one.
  Show(milliseconds(0), Surface::kPage, 6);
  EXPECT_EQ(widths, (std::vector<int>{4, 6}));
}

TEST_F(TabPicturesTest, GivesTheOpenListWithThePage) {
  const auto follower = Follow();
  Show(milliseconds(50));
  follower->Take();
  const auto stream = engine->sessions[0]->streams[0];
  stream->OnDropDown(ViewRect{1, 1, 4, 2});
  Show(milliseconds(5), Surface::kDropDown);
  auto taken = follower->Take();
  ASSERT_TRUE(taken && taken->picture.drop_down);
  EXPECT_EQ(taken->time_us, Now() - 5000);
  // The page draws nothing when the list closes, but looks different now.
  Pass(milliseconds(100));
  stream->OnDropDown(std::nullopt);
  Run();
  taken = follower->Take();
  ASSERT_TRUE(taken);
  EXPECT_FALSE(taken->picture.drop_down);
  EXPECT_EQ(taken->time_us, Now());
}

TEST_F(TabPicturesTest, GivesNothingUnderABlindfold) {
  const auto follower = Follow();
  Show();
  EXPECT_EQ(Told(), "size4x2 new ");
  Blindfold(true);
  EXPECT_EQ(Told(), "hidden ");
  // Not taken in time.
  EXPECT_FALSE(follower->Take());
  Show();
  EXPECT_EQ(Told(), "");
  EXPECT_FALSE(follower->Take());
}

TEST_F(TabPicturesTest, GivesNothingOfABlindfoldedTimeAfterwards) {
  const auto follower = Follow();
  Blindfold(true);
  Show();
  Pass(milliseconds(100));
  Told();
  EXPECT_EQ(TimesAskedToDraw(), 0U);
  Blindfold(false);
  EXPECT_EQ(Told(), "shown ");
  EXPECT_EQ(last_.time_us, Now());
  EXPECT_EQ(TimesAskedToDraw(), 1U);
  // Drawn under the blindfold, but it arrives only now.
  Pass(milliseconds(10));
  Show(milliseconds(11));
  EXPECT_EQ(Told(), "");
  EXPECT_FALSE(follower->Take());
  EXPECT_EQ(TimesAskedToDraw(), 2U);
  Show(milliseconds(9));
  EXPECT_EQ(Told(), "size4x2 new ");
  EXPECT_TRUE(follower->Take());
  EXPECT_EQ(TimesAskedToDraw(), 2U);
}

TEST_F(TabPicturesTest, GivesNoPictureThatWasBegunUnderABlindfold) {
  const auto follower = Follow();
  Blindfold(true);
  Blindfold(false);
  Pass(milliseconds(10));
  drawing_us_ = 5000;
  Show(milliseconds(6));
  EXPECT_FALSE(follower->Take());
  Show(milliseconds(4));
  const auto taken = follower->Take();
  ASSERT_TRUE(taken);
  EXPECT_EQ(taken->time_us, Now() - 4000) << "when it was there";
}

TEST_F(TabPicturesTest, GivesNoListOfABlindfoldedTimeEither) {
  const auto follower = Follow();
  Show();
  const auto stream = engine->sessions[0]->streams[0];
  Blindfold(true);
  stream->OnDropDown(ViewRect{0, 0, 4, 2});
  Show(milliseconds(0), Surface::kDropDown);
  Pass(milliseconds(10));
  Blindfold(false);
  Told();
  Pass(milliseconds(10));
  Show();
  EXPECT_EQ(Told(), "");
  EXPECT_FALSE(follower->Take());
}

TEST_F(TabPicturesTest, ALateFollowerGetsNothingOfABlindfoldedTime) {
  Blindfold(true);
  Show();
  const auto early = Follow();
  EXPECT_EQ(Told(), "hidden ");
  Pass(milliseconds(10));
  Blindfold(false);
  Told();
  const auto late = Follow();
  EXPECT_EQ(Told(), "");
  EXPECT_FALSE(late->Take());
  EXPECT_GE(TimesAskedToDraw(), 1U);
  Pass(milliseconds(10));
  Show();
  EXPECT_TRUE(early->Take());
  EXPECT_TRUE(late->Take());
}

TEST_F(TabPicturesTest, WaitsForTheClockIfThereWasABlindfold) {
  clock_ = std::make_shared<SessionClock>();
  const auto follower = Follow();
  // Nothing to hide yet.
  Show();
  EXPECT_EQ(last_.time_us, Now());
  EXPECT_TRUE(follower->Take());
  Blindfold(true);
  Pass(milliseconds(10));
  Blindfold(false);
  Pass(milliseconds(10));
  Told();
  Show();
  EXPECT_EQ(Told(), "");
  Pass(milliseconds(50));
  Pass(milliseconds(50));
  EXPECT_EQ(Told(), "");
  EXPECT_EQ(engine->sessions[0]->calls.back(), "start clock");
  clock_->Set(kAhead, 0);
  Pass(milliseconds(50));
  EXPECT_EQ(Told(), "new ");
  EXPECT_TRUE(follower->Take());
}

TEST_F(TabPicturesTest, GivesNothingWhenTheSessionEndsUnderABlindfold) {
  const auto follower = Follow();
  Blindfold(true);
  Told();
  Show();
  Engine().OnClosed("failed");
  Run();
  EXPECT_EQ(Told(), "end ");
  EXPECT_FALSE(follower->Take());
}

TEST_F(TabPicturesTest, ABlindfoldOfAnotherSessionDoesNotMatter) {
  const auto follower = Follow();
  OpenTab();
  Blindfold(true);
  EXPECT_EQ(Told(), "");
  Show();
  EXPECT_TRUE(follower->Take());
}

TEST_F(TabPicturesTest, EndsWithTheTabOrWhenAsked) {
  const auto first = Follow();
  const auto second = Follow();
  Show();
  Told();
  first->End();
  first->End();
  EXPECT_EQ(Told(), "end ");
  // Given before the end.
  EXPECT_TRUE(first->Take());
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(Told(), "end ");
  Show();
  EXPECT_EQ(Told(), "");
  tab_ = "t-none";
  Follow();
  EXPECT_EQ(Told(), "end ");
}

}  // namespace
}  // namespace t1000
