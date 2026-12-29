// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/pointer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <set>
#include <string>
#include <vector>

namespace t1000 {
namespace {

const ViewSize kView{1280, 800, 1};

std::string Text(ViewPoint point) {
  return std::to_string(point.x) + "," + std::to_string(point.y);
}

class SessionPointerTest : public testing::Test {
 protected:
  // Goes there, and returns the first and the last place on the way.
  std::string Go(ViewPoint to, const ViewSize& view = kView) {
    way_ = pointer_.WayTo({to}, view);
    PointerInput last;
    last.x = way_.back().point.x;
    last.y = way_.back().point.y;
    pointer_.Note(last);
    return Text(way_.front().point) + " " + Text(way_.back().point);
  }

  SessionPointer pointer_{PointerOptions()};
  std::vector<SessionPointer::Step> way_;
};

TEST_F(SessionPointerTest, GoesOnFromWhereItIs) {
  Go({100, 100});
  EXPECT_EQ(Go({200, 100}), "110,100 200,100");
  EXPECT_EQ(way_.size(), 10u);
  EXPECT_EQ(Go({200, 95}), "200,95 200,95");
  EXPECT_EQ(Go({200, 95}), "200,95 200,95") << "it is there already";
  pointer_.Note(WheelInput{10, 10, 0, 5, 0});
  pointer_.Note(TextInput{"a"});
  EXPECT_EQ(Go({10, 30}), "10,20 10,30");
}

TEST_F(SessionPointerTest, PassesEverythingOfTwentyPixels) {
  Go({0, 0});
  Go({1000, 700});
  for (size_t i = 1; i < way_.size(); ++i) {
    const ViewPoint one = way_[i - 1].point;
    const ViewPoint next = way_[i].point;
    EXPECT_LE(std::hypot(next.x - one.x, next.y - one.y), 20);
  }
}

TEST_F(SessionPointerTest, TakesNoMoreStepsHoweverFarItIs) {
  constexpr int kFar = std::numeric_limits<int>::max();
  Go({0, 0});
  EXPECT_EQ(Go({kFar, 0}), "19522579,0 2147483647,0");
  EXPECT_EQ(way_.size(), 110u);
}

TEST_F(SessionPointerTest, ComesInAtTheNearestEdge) {
  const std::vector<std::pair<ViewPoint, std::string>> places = {
      {{30, 400}, "10,400"},
      {{1249, 400}, "1269,400"},
      {{600, 30}, "600,10"},
      {{600, 769}, "600,789"}};
  for (const auto& [to, first] : places) {
    const auto way = SessionPointer(PointerOptions()).WayTo({to}, kView);
    EXPECT_EQ(way.size(), 3u);
    EXPECT_EQ(Text(way.front().point), first);
  }
}

TEST_F(SessionPointerTest, StaysInsideASmallerView) {
  Go({1200, 700});
  EXPECT_EQ(Go({379, 299}, {400, 300, 1}), "389,299 379,299");
}

TEST_F(SessionPointerTest, TakesAsManyStepsAsItHasTo) {
  Go({0, 0});
  EXPECT_EQ(pointer_.WayTo({{10, 0}, 10}, kView).size(), 10u);
  const auto found = std::make_shared<PointerTarget>();
  found->middle = {0, 7};
  found->width = found->height = 100;
  EXPECT_EQ(Text(pointer_.WayTo({{}, 1, found}, kView).back().point), "0,7");
}

TEST(SessionPointerRestTest, TheSeedDecidesHowLongItRests) {
  const auto rests = [](uint64_t seed) {
    SessionPointer pointer({PointerStyle::kDirect, seed});
    std::vector<int64_t> all;
    for (int i = 0; i < 1000; ++i) {
      all.push_back(std::chrono::duration_cast<std::chrono::milliseconds>(
                        pointer.RestFor(Rest::kButtonDown))
                        .count());
    }
    return all;
  };
  const auto some = rests(7);
  EXPECT_EQ(rests(7), some);
  EXPECT_NE(rests(8), some);
  const std::set<int64_t> different(some.begin(), some.end());
  EXPECT_EQ(*different.begin(), 40);
  EXPECT_EQ(*different.rbegin(), 90);
  EXPECT_EQ(different.size(), 51u);
  EXPECT_EQ(SessionPointer(PointerOptions()).RestFor(Rest::kBeforeClick),
            TaskQueue::Duration::zero());
}

// A hand, with different seeds.
class NaturalPointerTest : public testing::TestWithParam<uint64_t> {
 protected:
  using Way = std::vector<SessionPointer::Step>;

  static constexpr ViewPoint kStart{100, 100};

  static SessionPointer At(ViewPoint place, uint64_t seed = GetParam()) {
    SessionPointer pointer({PointerStyle::kNatural, seed});
    PointerInput move;
    move.x = place.x;
    move.y = place.y;
    pointer.Note(move);
    return pointer;
  }
  static Way Go(ViewPoint to, uint64_t seed = GetParam()) {
    return At(kStart, seed).WayTo({to}, kView);
  }
  static std::string Text(const Way& way) {
    std::string text;
    for (const auto& [point, pause] : way) {
      text += t1000::Text(point) + "/" + std::to_string(pause.count()) + " ";
    }
    return text;
  }
  static int64_t Length(const Way& way) {
    TaskQueue::Duration length{};
    for (const auto& step : way) {
      length += step.pause;
    }
    return std::chrono::duration_cast<std::chrono::milliseconds>(length)
        .count();
  }
};

TEST_P(NaturalPointerTest, TheSeedDecidesTheWay) {
  EXPECT_EQ(Text(Go({900, 500})), Text(Go({900, 500})));
  EXPECT_NE(Text(Go({900, 500})), Text(Go({900, 500}, GetParam() + 1)));
}

TEST_P(NaturalPointerTest, GetsThereAndStaysInTheView) {
  for (const ViewPoint to : {ViewPoint{0, 0}, {1279, 799}, {101, 100}}) {
    const Way way = Go(to);
    EXPECT_EQ(t1000::Text(way.back().point), t1000::Text(to));
    for (const auto& step : way) {
      EXPECT_TRUE(step.point.x >= 0 && step.point.x < kView.width &&
                  step.point.y >= 0 && step.point.y < kView.height)
          << Text(way);
    }
  }
  EXPECT_EQ(Go(kStart).size(), 1u) << "it is there already";
}

TEST_P(NaturalPointerTest, IsSlowAtBothEndsAndNearItsLine) {
  const Way way = Go({1100, 100});
  const auto gap = [&way](size_t i) {
    return std::abs(way[i].point.x - way[i - 1].point.x);
  };
  int widest = 0;
  bool bends = false;
  for (size_t i = 1; i < way.size(); ++i) {
    widest = std::max(widest, gap(i));
    EXPECT_LT(std::abs(way[i].point.y - 100), 100);
    bends |= way[i].point.y != 100;
  }
  EXPECT_TRUE(bends);
  EXPECT_GT(widest, 5 * gap(1));
  EXPECT_GT(widest, 5 * gap(way.size() - 1));
}

TEST_P(NaturalPointerTest, FarAndSmallThingsTakeLonger) {
  const auto length = [](int distance, double size) {
    PointerTarget target;
    target.middle = {kStart.x + distance, kStart.y};
    target.width = target.height = size;
    return Length(At(kStart).WayTo(
        {{}, 1, std::make_shared<PointerTarget>(target)}, kView));
  };
  EXPECT_LT(length(50, 100), length(1000, 100));
  EXPECT_LT(length(1000, 100), length(1000, 5));
  EXPECT_GT(length(50, 100), 80);
  EXPECT_LT(length(1000, 5), 2000);
}

TEST_P(NaturalPointerTest, PointsSomewhereInTheMiddleHalf) {
  PointerTarget target;
  target.middle = {600, 300};
  target.width = 80;
  target.height = 20;
  const ViewPoint spot =
      At(kStart)
          .WayTo({{}, 1, std::make_shared<PointerTarget>(target)}, kView)
          .back()
          .point;
  EXPECT_LE(std::abs(spot.x - 600), 20);
  EXPECT_LE(std::abs(spot.y - 300), 5);
}

TEST_P(NaturalPointerTest, HitsNarrowTargets) {
  // From 10.4 to 13.4, so its middle is 11.9.
  PointerTarget target;
  target.middle = {611, 300};
  target.width = 3;
  target.height = 20;
  const int x =
      At(kStart)
          .WayTo({{}, 1, std::make_shared<PointerTarget>(target)}, kView)
          .back()
          .point.x;
  EXPECT_GE(x, 611);
  EXPECT_LE(x, 613);
}

TEST_P(NaturalPointerTest, GoesAnywhere) {
  constexpr int kFar = std::numeric_limits<int>::max();
  EXPECT_EQ(t1000::Text(Go({kFar, kFar}).back().point),
            t1000::Text(ViewPoint{kFar, kFar}));
  for (const auto& step :
       At({kFar - 90, 5}).WayTo({{kFar, 5}}, {kFar, kFar, 1})) {
    EXPECT_GE(step.point.x, kFar - 200);
  }
  const Way way = At(kStart).WayTo({{7, 8}}, {0, 0, 1});
  EXPECT_EQ(Text(way), "7,8/" + std::to_string(way[0].pause.count()) + " ")
      << "nobody knows the size of the view";
}

TEST_P(NaturalPointerTest, ADragHasEnoughSteps) {
  EXPECT_GE(At(kStart).WayTo({{103, 100}, 10}, kView).size(), 10u);
}

INSTANTIATE_TEST_SUITE_P(Seeds,
                         NaturalPointerTest,
                         testing::Range<uint64_t>(1, 40));

TEST(NaturalRestTest, ADoubleClickIsAlwaysOne) {
  SessionPointer pointer({PointerStyle::kNatural, 1});
  bool is_slow = false;
  for (int i = 0; i < 1000; ++i) {
    // From one down to the next.
    EXPECT_LT(pointer.RestFor(Rest::kQuickClick) +
                  pointer.RestFor(Rest::kBetweenClicks),
              std::chrono::milliseconds(300));
    const auto down = pointer.RestFor(Rest::kButtonDown);
    EXPECT_GE(down, std::chrono::milliseconds(60));
    EXPECT_LE(down, std::chrono::milliseconds(600));
    is_slow |= down > std::chrono::milliseconds(250);
  }
  EXPECT_TRUE(is_slow) << "now and then";
}

// The same on every machine.
TEST(SeededNumbersTest, KeepsItsNumbers) {
  SeededNumbers numbers(1);
  std::vector<int> some;
  for (int i = 0; i < 5; ++i) {
    some.push_back(numbers.Between(-10, 1000));
  }
  EXPECT_EQ(some, (std::vector<int>{676, 573, 737, 469, 482}));
  EXPECT_EQ(numbers.Between(3, 3), 3);
}

}  // namespace
}  // namespace t1000
