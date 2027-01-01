// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "feed/tab_feed.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace t1000 {
namespace {

class TabFeedTest : public testing::Test {
 protected:
  // |meanwhile| happens while the picture is copied.
  void Bring(
      uint64_t sequence,
      Surface surface = Surface::kPage,
      const std::function<void()>& meanwhile = [] {}) {
    PictureInfo info;
    info.surface = surface;
    info.document = document_;
    info.generation = generation_;
    info.sequence = sequence;
    info.width = 2;
    info.height = 2;
    info.stride = 8;
    feed_.OnPicture(info, [&meanwhile](uint8_t* pixels, size_t size) {
      std::fill_n(pixels, size, uint8_t{1});
      meanwhile();
      return true;
    });
  }

  // The same for one that stays on the graphics card.
  void BringOnCard(uint64_t sequence) {
    class OnCard final : public CardPicture {
     public:
      explicit OnCard(TabFeedTest& test) : test_(test) { ++test_.on_card_; }
      ~OnCard() override { --test_.on_card_; }
      bool Read(uint8_t* pixels, size_t size) override {
        ++test_.reads_;
        std::fill_n(pixels, size, uint8_t{2});
        return true;
      }

     private:
      TabFeedTest& test_;
    };
    PictureInfo info;
    info.document = document_;
    info.generation = generation_;
    info.sequence = sequence;
    info.width = 2;
    info.height = 2;
    info.stride = 8;
    feed_.OnCardPicture(info, std::make_shared<OnCard>(*this));
  }

  void Change(uint64_t generation) {
    feed_.OnGeometry(generation, {2, 2});
    generation_ = generation;
  }

  SubscriberId Subscribe() {
    return feed_.Subscribe([this] { ++told_; });
  }

  // The sequence of the page's picture that a subscriber takes, or 0.
  uint64_t Take(SubscriberId subscriber) {
    const auto news = feed_.Take(subscriber);
    return news.picture ? news.picture->page->info().sequence : 0;
  }

  // The same for the latest picture, as far as it is there now.
  uint64_t Latest(const PictureWish& wish = {}) {
    auto sequence = std::make_shared<uint64_t>(0);
    feed_.WhenPicture(wish, [sequence](std::optional<FeedPicture> picture) {
      *sequence = picture ? picture->page->info().sequence : 0;
    });
    return *sequence;
  }

  FeedPicture Now() {
    // Shared, because the feed keeps the function if there is no picture yet.
    auto now = std::make_shared<FeedPicture>();
    feed_.WhenPicture({}, [now](std::optional<FeedPicture> picture) {
      *now = picture.value_or(FeedPicture());
    });
    return *now;
  }

  int on_card_ = 0;  // So many places there are taken.
  int reads_ = 0;
  TabFeed feed_{"t-1"};
  uint64_t document_ = 1;
  uint64_t generation_ = 1;
  int told_ = 0;
};

TEST_F(TabFeedTest, ReadsNothingFromTheCardThatNobodyLooksAt) {
  const SubscriberId subscriber = Subscribe();
  for (uint64_t sequence = 1; sequence <= 5; ++sequence) {
    BringOnCard(sequence);
    EXPECT_EQ(on_card_, 1) << "only the newest";
  }
  EXPECT_EQ(told_, 1);
  const auto news = feed_.Take(subscriber);
  EXPECT_EQ(news.dropped, 4u);
  EXPECT_EQ(news.picture->page->info().sequence, 5u);
  EXPECT_EQ(reads_, 0);
  EXPECT_EQ(news.picture->page->pixels()[0], 2);
  EXPECT_EQ(Now().page->pixels()[15], 2) << "it is the same picture";
  EXPECT_EQ(reads_, 1);
  EXPECT_EQ(on_card_, 0);
  // Pictures of the CPU may come in between.
  Bring(6);
  EXPECT_EQ(Now().page->pixels()[0], 1);
  BringOnCard(7);
  EXPECT_EQ(Take(subscriber), 7u);
  feed_.End();
  EXPECT_EQ(on_card_, 0);
}

TEST_F(TabFeedTest, PassesSoundOnToThoseWhoListen) {
  int reads = 0;
  const auto play = [&](const SoundInfo& info, bool works = true) {
    feed_.OnSound(info, [&](std::vector<float>& samples) {
      ++reads;
      std::fill(samples.begin(), samples.end(), 0.5F);
      return works;
    });
  };
  SoundInfo info;
  info.time_us = 7;
  info.rate = 48000;
  info.channels = 2;
  info.frames = 3;
  play(info);
  EXPECT_EQ(reads, 0) << "nobody listens";
  std::vector<std::shared_ptr<const Sound>> heard;
  const auto listen = [&] {
    return feed_.Listen([&](const auto& sound) { heard.push_back(sound); });
  };
  const SubscriberId first = listen();
  listen();
  play(info);
  EXPECT_EQ(reads, 1);
  ASSERT_EQ(heard.size(), 2u);
  EXPECT_EQ(heard[0], heard[1]);
  EXPECT_EQ(heard[0]->info.time_us, 7u);
  EXPECT_EQ(heard[0]->samples, std::vector<float>(6, 0.5F));
  play(info, false);
  info.frames = -1;
  play(info);
  EXPECT_EQ(heard.size(), 2u);
  feed_.StopListening(first);
  feed_.End();
  ASSERT_EQ(heard.size(), 3u);
  EXPECT_FALSE(heard[2]);
  // There is nothing to wait for any more.
  listen();
  ASSERT_EQ(heard.size(), 4u);
  EXPECT_FALSE(heard[3]);
}

TEST_F(TabFeedTest, AListenerThatStopsOrEndsHearsNoMore) {
  const SoundInfo info{7, nullptr, 48000, 1, 1};
  std::vector<std::string> heard;
  SubscriberId second = 0;
  feed_.Listen([&](const auto& sound) {
    heard.push_back(sound ? "first" : "first ends");
    feed_.StopListening(second);
  });
  second = feed_.Listen([&](const auto&) { heard.push_back("second"); });
  feed_.OnSound(info, [](std::vector<float>&) { return true; });
  EXPECT_EQ(heard, (std::vector<std::string>{"first"}));
  // The tab ends while a piece is on its way.
  feed_.OnSound(info, [&](std::vector<float>&) {
    feed_.End();
    return true;
  });
  EXPECT_EQ(heard, (std::vector<std::string>{"first", "first ends"}));
}

TEST_F(TabFeedTest, WantsSoundWhileSomebodyListens) {
  EXPECT_FALSE(feed_.WantsSound());
  const SubscriberId watcher = feed_.Subscribe([] {});
  EXPECT_FALSE(feed_.WantsSound()) << "pictures are not sound";
  const SubscriberId one = feed_.Listen([](const auto&) {});
  const SubscriberId two = feed_.Listen([](const auto&) {});
  feed_.StopListening(one);
  EXPECT_TRUE(feed_.WantsSound());
  feed_.StopListening(two);
  EXPECT_FALSE(feed_.WantsSound());
  feed_.Unsubscribe(watcher);
}

TEST_F(TabFeedTest, ACallThatEndsTheTabIsFollowedByTheLastOne) {
  const SoundInfo info{7, nullptr, 48000, 1, 1};
  const auto play = [&] {
    feed_.OnSound(info, [](std::vector<float>&) { return true; });
  };
  std::string log;
  feed_.Listen([&](const auto& sound) {
    log += sound ? "(" : "[";
    if (sound) {
      if (log.size() < 2) {
        play();
      }
      feed_.End();
    }
    log += sound ? ")" : "]";
  });
  play();
  EXPECT_EQ(log, "()()[]");
  play();
  EXPECT_EQ(log, "()()[]") << "nothing comes after the end";
}

TEST_F(TabFeedTest, NobodyWhoHasStoppedHearsOfTheEnd) {
  const SubscriberId listener =
      feed_.Listen([](const auto&) { ADD_FAILURE(); });
  feed_.WhenPicture({}, [&](const std::optional<FeedPicture>&) {
    feed_.StopListening(listener);
  });
  feed_.End();
}

TEST_F(TabFeedTest, WhoStopsWaitsForTheCallThatIsGoingOn) {
  const SoundInfo info{7, nullptr, 48000, 1, 1};
  std::promise<void> begun;
  std::promise<void> go_on;
  std::atomic<bool> over{false};
  const SubscriberId listener = feed_.Listen([&](const auto&) {
    begun.set_value();
    go_on.get_future().wait();
    // It may use the feed meanwhile.
    feed_.WhenPicture({}, [](const std::optional<FeedPicture>&) {});
    over = true;
  });
  std::thread player(
      [&] { feed_.OnSound(info, [](std::vector<float>&) { return true; }); });
  begun.get_future().wait();
  std::atomic<bool> stopped{false};
  std::thread stopper([&] {
    feed_.StopListening(listener);
    EXPECT_TRUE(over);
    stopped = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_FALSE(stopped);
  go_on.set_value();
  stopper.join();
  player.join();
}

TEST_F(TabFeedTest, EveryoneWhoStopsWaitsForTheCallThatIsGoingOn) {
  const SoundInfo info{7, nullptr, 48000, 1, 1};
  // Whether the call has stopped the listener itself before.
  for (const bool from_inside : {false, true}) {
    std::promise<SubscriberId> known;
    std::promise<void> begun;
    std::promise<void> go_on;
    std::atomic<bool> over{false};
    const SubscriberId listener = feed_.Listen([&](const auto&) {
      if (from_inside) {
        feed_.StopListening(known.get_future().get());
      }
      begun.set_value();
      go_on.get_future().wait();
      over = true;
    });
    known.set_value(listener);
    std::thread player(
        [&] { feed_.OnSound(info, [](std::vector<float>&) { return true; }); });
    begun.get_future().wait();
    std::atomic<int> stopped{0};
    const auto stop = [&] {
      feed_.StopListening(listener);
      EXPECT_TRUE(over);
      ++stopped;
    };
    std::thread one(stop);
    std::thread two(stop);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(stopped, 0) << from_inside;
    go_on.set_value();
    one.join();
    two.join();
    player.join();
    feed_.OnSound(info, [](std::vector<float>&) {
      ADD_FAILURE() << "nobody listens any more";
      return true;
    });
  }
}

TEST_F(TabFeedTest, AListenerThatHasStoppedItselfIsForgotten) {
  const SoundInfo info{7, nullptr, 48000, 1, 1};
  SubscriberId listener = 0;
  int calls = 0;
  listener = feed_.Listen([&](const auto&) {
    ++calls;
    feed_.StopListening(listener);
  });
  int reads = 0;
  for (int i = 0; i < 2; ++i) {
    feed_.OnSound(info, [&](std::vector<float>&) {
      ++reads;
      return true;
    });
  }
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(reads, 1);
}

TEST_F(TabFeedTest, TheEndIsTheLastCallAlsoWithManyThreads) {
  const SoundInfo info{7, nullptr, 48000, 1, 1};
  for (int round = 0; round < 200; ++round) {
    TabFeed feed("t-1");
    std::atomic<int> inside{0};
    std::atomic<bool> ended{false};
    feed.Listen([&](const std::shared_ptr<const Sound>& sound) {
      EXPECT_EQ(++inside, 1);
      EXPECT_FALSE(ended);
      ended = !sound;
      --inside;
    });
    std::thread player([&] {
      for (int i = 0; i < 20; ++i) {
        feed.OnSound(info, [](std::vector<float>&) { return true; });
      }
    });
    feed.End();
    player.join();
    EXPECT_TRUE(ended);
  }
}

TEST_F(TabFeedTest, KeepsTheLatestPicture) {
  EXPECT_EQ(Latest(), 0u);
  Bring(1);
  Bring(2);
  EXPECT_EQ(Latest(), 2u);
  EXPECT_EQ(Latest(), 2u) << "looking takes nothing away";
  EXPECT_EQ(Now().page->tab(), "t-1");
}

TEST_F(TabFeedTest, ASubscriberIsToldOnceAndTakesTheNewest) {
  const SubscriberId subscriber = Subscribe();
  EXPECT_EQ(Take(subscriber), 0u);
  Bring(1);
  Bring(2);
  Bring(3);
  EXPECT_EQ(told_, 1);
  const auto news = feed_.Take(subscriber);
  EXPECT_EQ(news.picture->page->info().sequence, 3u);
  EXPECT_EQ(news.dropped, 2u);
  EXPECT_FALSE(news.ended);
  EXPECT_EQ(Take(subscriber), 0u) << "nothing new";
  Bring(4);
  EXPECT_EQ(told_, 2);
  EXPECT_EQ(feed_.Take(subscriber).dropped, 2u) << "none missed this time";
}

TEST_F(TabFeedTest, SubscribersDoNotAffectEachOther) {
  const SubscriberId slow = Subscribe();
  const SubscriberId fast = Subscribe();
  for (uint64_t sequence = 1; sequence <= 5; ++sequence) {
    Bring(sequence);
    const auto news = feed_.Take(fast);
    EXPECT_EQ(news.picture->page->info().sequence, sequence);
    EXPECT_EQ(news.dropped, 0u);
  }
  const auto news = feed_.Take(slow);
  EXPECT_EQ(news.picture->page->info().sequence, 5u);
  EXPECT_EQ(news.dropped, 4u);
}

TEST_F(TabFeedTest, ANewSubscriberCanTakeWhatIsThere) {
  Bring(1);
  const SubscriberId subscriber = Subscribe();
  EXPECT_EQ(told_, 0);
  EXPECT_EQ(Take(subscriber), 1u);
  EXPECT_EQ(Take(subscriber), 0u);
}

TEST_F(TabFeedTest, TellsNobodyWhoHasLeft) {
  const SubscriberId subscriber = Subscribe();
  feed_.Unsubscribe(subscriber);
  Bring(1);
  EXPECT_EQ(told_, 0);
  EXPECT_EQ(Take(subscriber), 0u);
}

TEST_F(TabFeedTest, ASubscriberMayUseTheFeedWhenTold) {
  SubscriberId subscriber = 0;
  uint64_t taken = 0;
  subscriber = feed_.Subscribe([&] { taken = Take(subscriber); });
  Bring(1);
  EXPECT_EQ(taken, 1u);
  Bring(2);
  EXPECT_EQ(taken, 2u);
}

TEST_F(TabFeedTest, IgnoresPicturesOfAnOldGeneration) {
  Change(2);
  Bring(1);
  generation_ = 1;
  Bring(2);
  EXPECT_EQ(Latest(), 1u);
}

TEST_F(TabFeedTest, AnOlderPictureThatTakesLongerDoesNotReplaceANewerOne) {
  const SubscriberId subscriber = Subscribe();
  Bring(10, Surface::kPage, [this] { Bring(11); });
  EXPECT_EQ(Latest(), 11u);
  const auto news = feed_.Take(subscriber);
  EXPECT_EQ(news.picture->page->info().sequence, 11u);
  EXPECT_EQ(news.dropped, 0u) << "it was never there to be missed";
  feed_.OnDropDown(ViewRect{0, 0, 2, 2});
  Bring(10, Surface::kDropDown, [this] { Bring(11, Surface::kDropDown); });
  EXPECT_EQ(Now().drop_down->info().sequence, 11u);
}

TEST_F(TabFeedTest, TellsThatAListHasClosed) {
  const SubscriberId subscriber = Subscribe();
  Bring(1);
  feed_.OnDropDown(ViewRect{0, 0, 2, 2});
  Bring(2, Surface::kDropDown);
  EXPECT_TRUE(feed_.Take(subscriber).picture->drop_down);
  told_ = 0;
  feed_.OnDropDown(std::nullopt);
  EXPECT_EQ(told_, 1);
  const auto news = feed_.Take(subscriber);
  ASSERT_TRUE(news.picture);
  EXPECT_FALSE(news.picture->drop_down);
  EXPECT_EQ(news.dropped, 0u);
  feed_.OnDropDown(std::nullopt);
  EXPECT_EQ(told_, 1) << "that is no news";
}

TEST_F(TabFeedTest, AListOfAnOldGenerationIsNotOnANewPicture) {
  Bring(1);
  feed_.OnDropDown(ViewRect{0, 0, 2, 2});
  Bring(2, Surface::kDropDown);
  Change(2);
  EXPECT_TRUE(Now().drop_down) << "both are old";
  Bring(3);
  EXPECT_FALSE(Now().stale);
  EXPECT_FALSE(Now().drop_down);
  Bring(4, Surface::kDropDown);
  EXPECT_EQ(Now().drop_down->info().sequence, 4u);
}

TEST_F(TabFeedTest, APictureIsStaleUntilTheNextOneOfTheNewGeneration) {
  Bring(1);
  EXPECT_FALSE(Now().stale);
  Change(2);
  EXPECT_TRUE(Now().stale);
  EXPECT_EQ(Latest(), 1u);
  EXPECT_EQ(Latest({.fresh = true}), 0u);
  Bring(2);
  EXPECT_FALSE(Now().stale);
  EXPECT_EQ(Latest({.fresh = true}), 2u);
}

TEST_F(TabFeedTest, WaitsForTheWishedPicture) {
  std::vector<uint64_t> done;
  const auto wait = [&](const PictureWish& wish) {
    feed_.WhenPicture(wish, [&](std::optional<FeedPicture> picture) {
      done.push_back(picture ? picture->page->info().sequence : 0);
    });
  };
  wait({});
  wait({.document = 2});
  EXPECT_TRUE(done.empty());
  Bring(1);
  EXPECT_EQ(done, std::vector<uint64_t>{1});
  Bring(2);
  document_ = 2;
  Bring(3);
  Bring(4);
  EXPECT_EQ(done, (std::vector<uint64_t>{1, 3})) << "each is called once";
}

TEST_F(TabFeedTest, TheEndCompletesEverythingAndLetsGo) {
  const SubscriberId subscriber = Subscribe();
  Bring(1);
  std::weak_ptr<const Picture> kept = Now().page;
  const auto held = Now().page;
  int refused = 0;
  const auto count = [&](std::optional<FeedPicture> picture) {
    refused += !picture;
  };
  feed_.WhenPicture({.document = 9}, count);
  EXPECT_EQ(refused, 0);
  EXPECT_FALSE(feed_.HasEnded());
  feed_.End();
  EXPECT_TRUE(feed_.HasEnded());
  EXPECT_EQ(refused, 1);
  EXPECT_EQ(told_, 2);
  const auto news = feed_.Take(subscriber);
  EXPECT_TRUE(news.ended);
  EXPECT_FALSE(news.picture);
  feed_.WhenPicture({}, count);
  EXPECT_EQ(refused, 2);
  Bring(2);
  EXPECT_EQ(told_, 2);
  EXPECT_EQ(held->pixels()[0], 1);
  EXPECT_EQ(kept.use_count(), 1) << "only the holder is left";
  feed_.End();
  EXPECT_EQ(told_, 2);
}

TEST_F(TabFeedTest, HasTheDropDownListWhileItIsOpen) {
  Bring(1);
  Bring(1, Surface::kDropDown);
  EXPECT_FALSE(Now().drop_down) << "none is open";
  const SubscriberId subscriber = Subscribe();
  Take(subscriber);
  feed_.OnDropDown(ViewRect{10, 20, 30, 40});
  EXPECT_FALSE(Now().drop_down);
  Bring(2, Surface::kDropDown);
  EXPECT_EQ(told_, 1);
  const auto news = feed_.Take(subscriber);
  EXPECT_EQ(news.picture->page->info().sequence, 1u);
  EXPECT_EQ(news.picture->drop_down->info().sequence, 2u);
  EXPECT_EQ(news.picture->drop_down_bounds.y, 20);
  feed_.OnDropDown(ViewRect{11, 21, 30, 40});
  EXPECT_EQ(Now().drop_down_bounds.x, 11);
  EXPECT_TRUE(Now().drop_down);
  feed_.OnDropDown(std::nullopt);
  EXPECT_FALSE(Now().drop_down);
  EXPECT_EQ(Latest(), 1u);
}

TEST_F(TabFeedTest, APictureOfTheListDoesNotReplaceOneOfThePage) {
  feed_.OnDropDown(ViewRect{0, 0, 2, 2});
  Bring(1, Surface::kDropDown);
  EXPECT_FALSE(Now().page) << "a list alone is no picture";
  const SubscriberId subscriber = Subscribe();
  Bring(1);
  Bring(2, Surface::kDropDown);
  EXPECT_EQ(feed_.Take(subscriber).dropped, 0u);
  Bring(3, Surface::kDropDown);
  Bring(4, Surface::kDropDown);
  EXPECT_EQ(feed_.Take(subscriber).dropped, 1u);
}

TEST_F(TabFeedTest, ServesManyThreads) {
  constexpr uint64_t kPictures = 2000;
  std::atomic<bool> ended = false;
  std::vector<std::thread> threads;
  for (int i = 0; i < 3; ++i) {
    threads.emplace_back([&] {
      const SubscriberId subscriber = feed_.Subscribe([] {});
      uint64_t last = 0;
      while (true) {
        const auto news = feed_.Take(subscriber);
        if (news.picture) {
          EXPECT_GT(news.picture->page->info().sequence, last);
          last = news.picture->page->info().sequence;
          EXPECT_EQ(news.picture->page->pixels()[15], 1);
        }
        if (news.ended) {
          break;
        }
      }
      feed_.Unsubscribe(subscriber);
    });
  }
  threads.emplace_back([&] {
    while (!ended) {
      feed_.WhenPicture({.fresh = true}, [](std::optional<FeedPicture>) {});
    }
  });
  for (uint64_t sequence = 1; sequence <= kPictures; ++sequence) {
    if (sequence % 10 == 0) {
      Change(generation_ + 1);
    }
    Bring(sequence);
  }
  feed_.End();
  ended = true;
  for (std::thread& thread : threads) {
    thread.join();
  }
}

TEST(TabFeedFollowersTest, KnowsWhetherSomebodyFollows) {
  TabFeed feed("t-1");
  EXPECT_FALSE(feed.IsFollowed());
  const SubscriberId watching = feed.Subscribe([] {});
  EXPECT_TRUE(feed.IsFollowed());
  feed.Unsubscribe(watching);
  EXPECT_FALSE(feed.IsFollowed());
  const SubscriberId listening =
      feed.Listen([](const std::shared_ptr<const Sound>&) {});
  EXPECT_TRUE(feed.IsFollowed());
  feed.StopListening(listening);
  EXPECT_FALSE(feed.IsFollowed());
}

}  // namespace
}  // namespace t1000
