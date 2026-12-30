// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pictures of tabs with real Alloy guests. See session_test.cc.
#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "feed/compose.h"
#include "feed/encode.h"
#include "read_png.h"
#include "session/shown_pictures.h"
#include "session_fixture.h"

namespace t1000 {
namespace {

constexpr Color kRed{255, 0, 0, 255};
constexpr Color kBlue{0, 0, 255, 255};

// True for a picture whose lower right corner has this color. There is no text.
auto HasColor(const Color& color) {
  return [color](const FeedPicture& picture) {
    const PictureInfo& info = picture.page->info();
    return ColorAt(*picture.page, info.width - 1, info.height - 1) == color;
  };
}

bool ShowsQuarters(const FeedPicture& picture) {
  const Picture& page = *picture.page;
  const int x = page.info().width / 4;
  const int y = page.info().height / 4;
  return ColorAt(page, x, y) == Color{200, 30, 60, 255} &&
         ColorAt(page, 3 * x, y) == Color{20, 160, 70, 255} &&
         ColorAt(page, x, 3 * y) == Color{40, 80, 220, 255} &&
         ColorAt(page, 3 * x, 3 * y) == Color{250, 210, 10, 255};
}

// The memory of this process that is really there, in bytes.
size_t ResidentMemory() {
  std::ifstream file("/proc/self/statm");
  size_t total = 0;
  size_t resident = 0;
  file >> total >> resident;
  return resident * static_cast<size_t>(getpagesize());
}

class FeedTest : public SessionTest {};

TEST_F(FeedTest, KeepsThePictureOfAStillPage) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/color/red", "red");
  {
    Follower follower(FeedOf(tab));
    ASSERT_TRUE(follower.WaitFor(HasColor(kRed)).page);
  }
  // Long after the last frame. Nothing new comes, and nobody has to wait.
  std::this_thread::sleep_for(std::chrono::seconds(3));
  Pending<PictureResult> pending;
  manager_->LatestPicture(tab, {}, pending.Function());
  const PictureResult result = pending.Get();
  ASSERT_FALSE(result.error);
  EXPECT_FALSE(result.picture.stale);
  EXPECT_EQ(result.picture.page->tab(), tab);
  EXPECT_EQ(result.picture.page->info().width, 1280);
  EXPECT_EQ(result.picture.page->info().height, 800);
  EXPECT_TRUE(HasColor(kRed)(result.picture));
}

TEST_F(FeedTest, TellsWhenAPictureWasDrawn) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/color/red", "red");
  const auto feed = FeedOf(tab);
  Follower follower(feed);
  const FeedPicture before = follower.WaitFor(HasColor(kRed));
  ASSERT_TRUE(before.page);
  const auto start = std::chrono::steady_clock::now();
  EXPECT_FALSE(IsDrawnAfter(before, start)) << "nobody has asked for a clock";
  while (!IsDrawnAfter(before, start) &&
         std::chrono::steady_clock::now() - start < std::chrono::seconds(20)) {
    manager_->StartClock(tab);
    std::this_thread::sleep_for(ShownPictures::kAskAgain);
  }
  EXPECT_EQ(IsDrawnAfter(before, start), false);
  EXPECT_EQ(IsDrawnAfter(before, start - std::chrono::minutes(5)), true);

  // The page is still, and only a new picture can be from after |then|.
  const auto then = std::chrono::steady_clock::now();
  manager_->DrawAgain(tab);
  const FeedPicture after =
      follower.WaitFor([then](const FeedPicture& picture) {
        return IsDrawnAfter(picture, then) == true;
      });
  ASSERT_TRUE(after.page);
  EXPECT_EQ(IsDrawnAfter(after, std::chrono::steady_clock::now()), false);
  const PictureInfo& info = after.page->info();
  EXPECT_LE(info.begin_time_us, info.capture_time_us);
  std::cout << "from the start of a picture to its capture: "
            << info.capture_time_us - info.begin_time_us << " us\n";
}

TEST_F(FeedTest, ASubscriberThatNeverTakesHoldsUpNobody) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/animated", "animated");
  Follower lazy(FeedOf(tab));
  Follower eager(FeedOf(tab));
  uint64_t last = 0;
  constexpr int kTaken = 30;
  for (int taken = 0; taken < kTaken; ++taken) {
    const FeedPicture picture =
        eager.WaitFor([](const FeedPicture&) { return true; });
    ASSERT_TRUE(picture.page);
    EXPECT_GT(picture.page->info().sequence, last);
    last = picture.page->info().sequence;
  }
  // One waits for it, and all others were dropped.
  const TabFeed::News news = lazy.Take();
  EXPECT_GE(news.dropped, static_cast<uint64_t>(kTaken - 2));
  ASSERT_TRUE(news.picture);
  EXPECT_GE(news.picture->page->info().sequence, last);
  EXPECT_TRUE(CloseTab(tab).known);
}

TEST_F(FeedTest, NeverMixesThePicturesOfTwoTabs) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string red = OpenTab(session);
  const std::string blue = OpenTab(session);
  Pending<NavigationResult> red_page = StartGoingTo(red, "/color/red");
  Pending<NavigationResult> blue_page = StartGoingTo(blue, "/color/blue");
  EXPECT_TRUE(EndedAs(red_page.Get(), NavigationOutcome::kLoaded));
  EXPECT_TRUE(EndedAs(blue_page.Get(), NavigationOutcome::kLoaded));
  Follower red_follower(FeedOf(red));
  Follower blue_follower(FeedOf(blue));
  const auto check = [](const std::string& tab, const Color& own,
                        const Color& other) {
    return [=](const FeedPicture& picture) {
      EXPECT_EQ(picture.page->tab(), tab);
      EXPECT_FALSE(HasColor(other)(picture));
      return HasColor(own)(picture);
    };
  };
  EXPECT_TRUE(red_follower.WaitFor(check(red, kRed, kBlue)).page);
  EXPECT_TRUE(blue_follower.WaitFor(check(blue, kBlue, kRed)).page);
}

TEST_F(FeedTest, PicturesOutliveTheirSessionAndReturnTheirMemory) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/animated", "animated");
  std::vector<std::shared_ptr<const Picture>> held;
  size_t bytes = 0;
  {
    Follower follower(FeedOf(tab));
    while (held.size() < 20) {
      held.push_back(
          follower.WaitFor([](const FeedPicture&) { return true; }).page);
      ASSERT_TRUE(held.back());
      // The card has only a few places for those that nobody has read.
      EXPECT_TRUE(held.back()->pixels());
      bytes += held.back()->size();
    }
    // And one that is read when the session is gone.
    held.push_back(
        follower.WaitFor([](const FeedPicture&) { return true; }).page);
    ASSERT_TRUE(held.back());
    EXPECT_TRUE(CloseTab(tab).known);
    EXPECT_TRUE(CloseSession(session).known);
  }
  EXPECT_EQ(LatestPicture(tab).error, PictureError::kClosed);
  for (const auto& picture : held) {
    const Color color = ColorAt(*picture, 0, 0);
    EXPECT_EQ(color, ColorAt(*picture, 1279, 799));
    EXPECT_EQ(color[3], 255);
  }
  const size_t before = ResidentMemory();
  held.clear();
  // Something else may have grown meanwhile, but not much.
  EXPECT_LT(ResidentMemory(), before - bytes / 10 * 9);
}

TEST_F(FeedTest, ResizesATabToAnotherScale) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session, {600, 500, 1.5});
  Follower follower(FeedOf(tab));
  EXPECT_TRUE(EndedAs(GoTo(tab, "/quarters"), NavigationOutcome::kLoaded));
  const FeedPicture before = follower.WaitFor(ShowsQuarters);
  ASSERT_TRUE(before.page);
  EXPECT_EQ(before.page->info().width, 900);
  EXPECT_EQ(before.page->info().height, 750);
  EXPECT_TRUE(WaitForTitle(tab, "600x500@1.5"));

  Pending<ResizeTabResult> resized;
  manager_->ResizeTab(tab, {400, 300, 2}, resized.Function());
  EXPECT_FALSE(resized.Get().error);
  const PictureResult after = LatestPicture(tab, {.fresh = true});
  ASSERT_FALSE(after.error);
  EXPECT_EQ(after.picture.page->info().width, 800);
  EXPECT_EQ(after.picture.page->info().height, 600);
  EXPECT_EQ(after.picture.page->info().scale, 2);
  EXPECT_TRUE(WaitForTitle(tab, "400x300@2"));
  Pending<ResizeTabResult> unchanged;
  manager_->ResizeTab(tab, {400, 300, 2}, unchanged.Function());
  EXPECT_FALSE(unchanged.Get().error) << "the same size once more";
  if (!ShowsQuarters(after.picture)) {
    follower.WaitFor([](const FeedPicture& picture) {
      return !picture.stale && ShowsQuarters(picture);
    });
  }
  EXPECT_TRUE(CloseTab(tab).known);
}

Color PixelOf(const Image& image, int x, int y) {
  const uint8_t* const pixel =
      image.pixels.data() + size_t{4} * (size_t{1} * y * image.width + x);
  return {pixel[2], pixel[1], pixel[0], pixel[3]};
}

TEST_F(FeedTest, AScreenshotHasTheExactColors) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  Follower follower(FeedOf(tab));
  EXPECT_TRUE(EndedAs(GoTo(tab, "/quarters"), NavigationOutcome::kLoaded));
  const FeedPicture picture = follower.WaitFor(ShowsQuarters);
  ASSERT_TRUE(picture.page);
  const Image image = ReadPng(EncodePng(Compose(picture)));
  ASSERT_EQ(image.width, 1280);
  ASSERT_EQ(image.height, 800);
  EXPECT_EQ(PixelOf(image, 320, 200), (Color{200, 30, 60, 255}));
  EXPECT_EQ(PixelOf(image, 960, 200), (Color{20, 160, 70, 255}));
  EXPECT_EQ(PixelOf(image, 320, 600), (Color{40, 80, 220, 255}));
  EXPECT_EQ(PixelOf(image, 960, 600), (Color{250, 210, 10, 255}));
  EXPECT_TRUE(CloseTab(tab).known);
}

TEST_F(FeedTest, AScreenshotShowsAnOpenDropDownList) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session, {640, 480, 2});
  Follower follower(FeedOf(tab));
  ExpectLoads(tab, "/select", "select");
  PointAtMiddle(tab, true);
  const FeedPicture open = follower.WaitFor(
      [](const FeedPicture& picture) { return !!picture.drop_down; });
  ASSERT_TRUE(open.drop_down);
  const Image image = Compose(open);
  const ViewRect& list = open.drop_down_bounds;
  EXPECT_GT(list.width, 200);
  EXPECT_GT(list.height, 50);
  // In the last of the six options.
  const int x = 2 * (list.x + list.width / 2);
  const int y = 2 * list.y + 2 * list.height * 11 / 12;
  EXPECT_EQ(PixelOf(image, x, y), (Color{20, 160, 70, 255}));
  EXPECT_EQ(ColorAt(*open.page, x, y), (Color{200, 30, 60, 255}))
      << "the page itself has no list";
  EXPECT_EQ(PixelOf(image, 5, 5), (Color{200, 30, 60, 255}));
  PointAtMiddle(tab, true);
  follower.WaitFor([](const FeedPicture& picture) {
    return !picture.drop_down && !picture.stale;
  });
  EXPECT_TRUE(CloseTab(tab).known);
}

TEST_F(FeedTest, KeepsTheLastPictureOfAPageThatCrashed) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/color/red", "red");
  Follower follower(FeedOf(tab));
  ASSERT_TRUE(follower.WaitFor(HasColor(kRed)).page);
  EXPECT_GT(KillRenderers(Children().at(0)), 0u);
  // The picture turns stale without anything to announce it.
  PictureResult kept;
  const auto deadline = std::chrono::steady_clock::now() + kPatience;
  do {
    kept = LatestPicture(tab);
    ASSERT_FALSE(kept.error);
    ASSERT_LT(std::chrono::steady_clock::now(), deadline) << "never stale";
  } while (!kept.picture.stale);
  EXPECT_TRUE(HasColor(kRed)(kept.picture));
}

}  // namespace
}  // namespace t1000
