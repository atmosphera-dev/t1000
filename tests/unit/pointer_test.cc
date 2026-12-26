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
    last.x = way_.back().x;
    last.y = way_.back().y;
    pointer_.Note(last);
    return Text(way_.front()) + " " + Text(way_.back());
  }

  SessionPointer pointer_{1};
  std::vector<ViewPoint> way_;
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
    EXPECT_LE(std::hypot(way_[i].x - way_[i - 1].x, way_[i].y - way_[i - 1].y),
              20);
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
    const auto way = SessionPointer(1).WayTo({to}, kView);
    EXPECT_EQ(way.size(), 3u);
    EXPECT_EQ(Text(way.front()), first);
  }
}

TEST_F(SessionPointerTest, StaysInsideASmallerView) {
  Go({1200, 700});
  EXPECT_EQ(Go({379, 299}, {400, 300, 1}), "389,299 379,299");
}

TEST_F(SessionPointerTest, TakesAsManyStepsAsItHasTo) {
  Go({0, 0});
  EXPECT_EQ(pointer_.WayTo({{10, 0}, 10}, kView).size(), 10u);
  const auto found = std::make_shared<ViewPoint>(ViewPoint{0, 7});
  EXPECT_EQ(Text(pointer_.WayTo({{}, 1, found}, kView).back()), "0,7");
}

TEST(SessionPointerRestTest, TheSeedDecidesHowLongItRests) {
  const auto rests = [](uint64_t seed) {
    SessionPointer pointer(seed);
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
