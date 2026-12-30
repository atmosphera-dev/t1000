// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/shown_pictures.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>

namespace t1000 {
namespace {

using std::chrono::microseconds;

const Caller kSomeAgent{"claude", CallerKind::kAgent};
const Caller kSomePerson{"Ann", CallerKind::kPerson};

TaskQueue::TimePoint At(int64_t time_us) {
  return TaskQueue::TimePoint(microseconds(time_us));
}

// The clock of the session is 1000 ahead, give or take 5.
std::shared_ptr<SessionClock> KnownClock() {
  auto clock = std::make_shared<SessionClock>();
  clock->Set(1000, 5);
  return clock;
}

std::shared_ptr<const Picture> DrawnAt(
    uint64_t begin_time_us,
    std::shared_ptr<const SessionClock> clock = KnownClock()) {
  PictureInfo info;
  info.begin_time_us = begin_time_us;
  info.capture_time_us = begin_time_us + 100000;
  info.clock = std::move(clock);
  return std::make_shared<const Picture>("t", info, nullptr);
}

FeedPicture Page(std::shared_ptr<const Picture> page,
                 std::shared_ptr<const Picture> list = nullptr) {
  FeedPicture picture;
  picture.page = std::move(page);
  picture.drop_down = std::move(list);
  return picture;
}

TEST(IsDrawnAfterTest, GoesByTheEarliestTimeOnTheClockOfTheMachine) {
  EXPECT_EQ(IsDrawnAfter(Page(DrawnAt(1505)), At(500)), false);
  EXPECT_EQ(IsDrawnAfter(Page(DrawnAt(1506)), At(500)), true);
}

TEST(IsDrawnAfterTest, CountsTheListAsWell) {
  EXPECT_EQ(IsDrawnAfter(Page(DrawnAt(2000), DrawnAt(1400)), At(500)), false);
  EXPECT_EQ(IsDrawnAfter(Page(DrawnAt(1400), DrawnAt(2000)), At(500)), false);
  EXPECT_EQ(IsDrawnAfter(Page(DrawnAt(2000), DrawnAt(2000)), At(500)), true);
}

TEST(IsDrawnAfterTest, DoesNotGuess) {
  EXPECT_EQ(IsDrawnAfter(Page(DrawnAt(9000, nullptr)), At(500)), std::nullopt);
  EXPECT_EQ(IsDrawnAfter(Page(DrawnAt(9000, std::make_shared<SessionClock>())),
                         At(500)),
            std::nullopt);
}

TEST(ShownPicturesTest, KnowsTheLastBlindfoldOfEachSession) {
  ShownPictures shown({});
  const auto ask = [&shown](const Caller& caller, const char* session,
                            uint64_t time) {
    return shown.Ask(caller, session, "t", Page(DrawnAt(time)));
  };
  EXPECT_EQ(ask(kSomeAgent, "s-1", 1400), PictureAnswer::kShow);
  shown.BlindfoldEnded("s-1", At(500));
  EXPECT_EQ(ask(kSomeAgent, "s-1", 1400), PictureAnswer::kPrivate);
  EXPECT_EQ(ask(kSomeAgent, "s-1", 1600), PictureAnswer::kShow);
  EXPECT_EQ(ask(kSomeAgent, "s-2", 1400), PictureAnswer::kShow);
  EXPECT_EQ(ask(kSomePerson, "s-1", 1400), PictureAnswer::kShow);
  shown.BlindfoldEnded("s-1", At(700));
  EXPECT_EQ(ask(kSomeAgent, "s-1", 1600), PictureAnswer::kPrivate);
  EXPECT_EQ(shown.Ask(kSomeAgent, "s-1", "t", Page(DrawnAt(9000, nullptr))),
            PictureAnswer::kNotYetKnown);
}

TEST(ShownPicturesTest, KnowsWhatIsAfterAllBlindfolds) {
  ShownPictures shown({});
  EXPECT_TRUE(shown.IsAfterBlindfolds("s-1", At(1)));
  shown.BlindfoldEnded("s-1", At(500));
  EXPECT_FALSE(shown.IsAfterBlindfolds("s-1", At(500)));
  EXPECT_TRUE(shown.IsAfterBlindfolds("s-1", At(501)));
  EXPECT_TRUE(shown.IsAfterBlindfolds("s-2", At(1)));
}

TEST(ShownPicturesTest, KnowsThatSoundIsMadeBeforeItIsPlayed) {
  ShownPictures shown({});
  SoundInfo sound;
  EXPECT_TRUE(shown.IsAfterBlindfolds("s-1", sound));
  shown.BlindfoldEnded("s-1", At(500));
  // Nobody can tell without a clock.
  EXPECT_FALSE(shown.IsAfterBlindfolds("s-1", sound));
  sound.clock = std::make_shared<SessionClock>();
  sound.time_us = 1'000'000'000;
  EXPECT_FALSE(shown.IsAfterBlindfolds("s-1", sound));
  const auto clock = std::make_shared<SessionClock>();
  clock->Set(1000, 0);
  sound.clock = clock;
  sound.time_us = 1500 + kSoundMadeAhead.count();
  EXPECT_FALSE(shown.IsAfterBlindfolds("s-1", sound));
  ++sound.time_us;
  EXPECT_TRUE(shown.IsAfterBlindfolds("s-1", sound));
  EXPECT_TRUE(shown.IsAfterBlindfolds("s-2", sound));
}

}  // namespace
}  // namespace t1000
