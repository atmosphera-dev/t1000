// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/tab_sound.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "session_command_test.h"

namespace t1000 {
namespace {

using std::chrono::milliseconds;

class TabSoundTest : public SessionCommandTest {
 protected:
  // The session's clock is ahead by this, exactly.
  static constexpr int64_t kAhead = 7'000'000;

  void SetUp() override {
    OpenTab();
    Pass(milliseconds(1000));  // So that no time is 0.
  }

  std::shared_ptr<SoundListener> Listen(const std::string& tab) {
    auto listener = std::make_shared<SoundListener>(
        source_, tab, [this](const TimedSound& sound) {
          times_.push_back(sound.sound ? sound.time_us : -1);
        });
    listener->Start();
    Run();
    return listener;
  }

  int64_t Now() const {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               services.core->Now().time_since_epoch())
        .count();
  }

  // The tab played this |ago|. It arrives now.
  void Play(milliseconds ago = milliseconds(0)) {
    SoundInfo info;
    info.time_us = static_cast<uint64_t>(
        Now() + kAhead - std::chrono::microseconds(ago).count());
    info.clock = clock_;
    info.rate = 48000;
    info.channels = info.frames = 1;
    engine->sessions[0]->streams[0]->OnSound(
        info, [](std::vector<float>&) { return true; });
    Run();
  }

  int64_t Count(const std::string& call) const {
    const auto& calls = engine->sessions[0]->calls;
    return std::count(calls.begin(), calls.end(), call);
  }

  const std::shared_ptr<SessionClock> clock_ = std::make_shared<SessionClock>();
  const std::shared_ptr<PictureSource> source_ = MakePictureSource(services);
  std::vector<int64_t> times_;  // -1 for the end.
};

TEST_F(TabSoundTest, SaysWhenTheTabPlayedIt) {
  clock_->Set(kAhead, 0);
  const auto listener = Listen(tab_);
  EXPECT_EQ(Count("start sound"), 1);
  Play(milliseconds(30));
  Play(milliseconds(20));
  EXPECT_EQ(times_, (std::vector<int64_t>{Now() - 30'000, Now() - 20'000}));
  listener->End();
  listener->End();
  Play();
  EXPECT_EQ(times_.size(), 3U);
  EXPECT_EQ(times_.back(), -1);
}

TEST_F(TabSoundTest, GivesNothingOfABlindfoldedTime) {
  clock_->Set(kAhead, 0);
  const auto listener = Listen(tab_);
  Blindfold(true);
  Play();
  Play(milliseconds(500));
  Pass(milliseconds(100));
  Blindfold(false);
  // Made under the blindfold, also where it is played after it.
  Play();
  Play(milliseconds(-200));
  Pass(milliseconds(210));
  Play(milliseconds(220));
  Play(milliseconds(10));
  EXPECT_TRUE(times_.empty());
  Play(milliseconds(9));
  EXPECT_EQ(times_, (std::vector<int64_t>{Now() - 9000}));
}

TEST_F(TabSoundTest, WaitsForTheClock) {
  const auto listener = Listen(tab_);
  EXPECT_EQ(Count("start clock"), 1);
  Play();
  EXPECT_EQ(Count("start clock"), 1);
  Pass(milliseconds(50));
  Play();
  Play();
  EXPECT_EQ(Count("start clock"), 2);
  EXPECT_TRUE(times_.empty());
  clock_->Set(kAhead, 0);
  Play();
  EXPECT_EQ(times_.size(), 1U);
}

TEST_F(TabSoundTest, EndsWithTheTab) {
  Listen("t-none");
  EXPECT_EQ(times_, (std::vector<int64_t>{-1}));
  const auto listener = Listen(tab_);
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(times_, (std::vector<int64_t>{-1, -1}));
}

}  // namespace
}  // namespace t1000
