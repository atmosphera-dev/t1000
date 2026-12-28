// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pictures and sound for plugins with real Alloy guests. See session_test.cc.
#include "plugins/tab_pictures.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "commands/session_services.h"
#include "plugins/tab_sound.h"
#include "session_fixture.h"

namespace t1000 {
namespace {

int64_t MachineTime() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

class TabPicturesGuestTest : public SessionTest {
 protected:
  void SetUp() override {
    SessionTest::SetUp();
    // The fixture owns the manager. There are weak pointers to this one.
    services_.emplace(MakeSessionServices(
        core_->queue(), core_->queue(),
        std::shared_ptr<SessionManager>(&*manager_, [](SessionManager*) {})));
    source_ = MakePictureSource(*services_);
  }

  void TearDown() override {
    if (follower_) {
      OnCore([this] { follower_->End(); });
    }
    follower_ = nullptr;
    source_ = nullptr;
    // The core thread has ended when these go.
    SessionTest::TearDown();
  }

  void OnCore(const std::function<void()>& action) {
    Pending<bool> done;
    core_->queue()->Post([&action, done = done.Function()] {
      action();
      done(true);
    });
    done.Get();
  }

  void Follow(const std::string& tab) {
    follower_ = std::make_shared<PictureFollower>(
        source_, tab, [this](const PictureNotice& notice) {
          std::lock_guard lock(told_mutex_);
          told_ = notice.kind == PictureNotice::Kind::kPicture;
          told_changed_.notify_all();
        });
    OnCore([this] { follower_->Start(); });
  }

  // The next picture, or nothing if there is none in |patience|.
  std::optional<TimedPicture> Next(std::chrono::seconds patience = kPatience) {
    const auto deadline = std::chrono::steady_clock::now() + patience;
    std::unique_lock lock(told_mutex_);
    while (true) {
      if (auto taken = follower_->Take()) {
        return taken;
      }
      if (!told_changed_.wait_until(lock, deadline, [this] { return told_; })) {
        return std::nullopt;
      }
      told_ = false;
    }
  }

  void Blindfold(const std::string& session, bool on) {
    OnCore([&] {
      const Caller agent{"test", CallerKind::kAgent};
      EXPECT_FALSE(on ? services_->sharing->TurnBlindfoldOn(agent, session)
                      : services_->sharing->TurnBlindfoldOff(agent, session));
    });
  }

  std::optional<SessionServices> services_;
  std::shared_ptr<PictureSource> source_;
  std::shared_ptr<PictureFollower> follower_;
  std::mutex told_mutex_;
  std::condition_variable told_changed_;
  bool told_ = false;  // Guarded by |told_mutex_|.
};

TEST_F(TabPicturesGuestTest, SaysWhenTheTabShowedAPicture) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  Follow(tab);
  const int64_t start = MachineTime();
  ExpectLoads(tab, "/animated", "animated");
  int64_t last = 0;
  int exact = 0;
  for (int i = 0; i < 60; ++i) {
    const auto picture = Next();
    ASSERT_TRUE(picture);
    EXPECT_LE(picture->time_us, MachineTime());
    EXPECT_GT(picture->time_us, last);
    last = picture->time_us;
    const PictureInfo& info = picture->picture.page->info();
    exact += info.clock->ToMachineTime(info.capture_time_us) == last;
  }
  EXPECT_GT(last, start);
  EXPECT_GE(exact, 30);
}

TEST_F(TabPicturesGuestTest, ShowsAStillPageAgainAfterABlindfold) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/color/red", "red");
  Follow(tab);
  ASSERT_TRUE(Next());
  // The page changes while nobody may see it, and then stands still.
  Blindfold(session, true);
  ExpectLoads(tab, "/color/blue", "blue");
  Pending<PictureResult> drawn;
  manager_->LatestPicture(tab, {.fresh = true}, drawn.Function());
  ASSERT_FALSE(drawn.Get().error);
  EXPECT_FALSE(Next(std::chrono::seconds(2)));
  const int64_t before = MachineTime();
  Blindfold(session, false);
  const auto after = Next();
  ASSERT_TRUE(after);
  EXPECT_GT(after->time_us, before);
  EXPECT_EQ(ColorAt(*after->picture.page, 1279, 799), (Color{0, 0, 255, 255}));
}

TEST_F(TabPicturesGuestTest, GivesNoPictureThatWasDrawnUnderABlindfold) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/animated", "animated");
  Follow(tab);
  ASSERT_TRUE(Next());
  // A page that draws all the time, so that some picture is always on its way.
  for (int i = 0; i < 20; ++i) {
    Blindfold(session, true);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(follower_->Take());
    const int64_t before = MachineTime();
    Blindfold(session, false);
    const auto after = Next();
    ASSERT_TRUE(after);
    const PictureInfo& info = after->picture.page->info();
    EXPECT_GT(info.clock->ToMachineTime(info.capture_time_us), before);
  }
}

TEST_F(TabPicturesGuestTest, GoesOnAfterABlindfoldWithAnOpenList) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/select", "select");
  Follow(tab);
  Pending<InputResult> clicked;
  manager_->SendInput(tab, "test", ClickAt{{640, 400}}, clicked.Function());
  EXPECT_FALSE(clicked.Get().error);
  std::optional<TimedPicture> picture;
  do {
    picture = Next();
    ASSERT_TRUE(picture);
  } while (!picture->picture.drop_down);
  Blindfold(session, true);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  const int64_t before = MachineTime();
  Blindfold(session, false);
  // Alloy draws only the page again (0.3.1). The list was drawn under the
  // blindfold, so it stays away until something changes in it.
  picture = Next();
  ASSERT_TRUE(picture);
  EXPECT_GT(picture->time_us, before);
  EXPECT_FALSE(picture->picture.drop_down);
  Pending<InputResult> pressed;
  manager_->SendInput(tab, "test", PressKeys{"ArrowDown"}, pressed.Function());
  EXPECT_FALSE(pressed.Get().error);
  do {
    picture = Next();
    ASSERT_TRUE(picture);
    EXPECT_GT(picture->time_us, before);
  } while (!picture->picture.drop_down);
}

// What kSoundMadeAhead relies on.
TEST_F(TabPicturesGuestTest, SoundArrivesSoonAfterItIsMade) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/tone", "tone");
  constexpr int kPieces = 100;
  int loud = 0;
  int64_t furthest_ahead_us = 0;
  std::promise<void> enough;
  const auto listener = std::make_shared<SoundListener>(
      source_, tab, [&](const TimedSound& given) {
        if (!given.sound || loud == kPieces) {
          return;
        }
        const std::vector<float>& samples = given.sound->samples;
        if (*std::max_element(samples.begin(), samples.end()) < 0.1F) {
          return;
        }
        const SoundInfo& info = given.sound->info;
        const int64_t end =
            given.time_us + int64_t{1'000'000} * info.frames / info.rate;
        furthest_ahead_us = std::max(furthest_ahead_us, end - MachineTime());
        if (++loud == kPieces) {
          enough.set_value();
        }
      });
  OnCore([&] { listener->Start(); });
  Pending<InputResult> clicked;
  manager_->SendInput(tab, "test", ClickAt{{10, 10}}, clicked.Function());
  EXPECT_FALSE(clicked.Get().error);
  EXPECT_EQ(enough.get_future().wait_for(kPatience), std::future_status::ready);
  OnCore([&] { listener->End(); });
  EXPECT_LT(furthest_ahead_us, kSoundMadeAhead.count() / 2);
}

}  // namespace
}  // namespace t1000
