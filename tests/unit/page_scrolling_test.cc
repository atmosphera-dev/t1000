// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/scrolling.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "page_builder.h"
#include "print_input.h"

namespace t1000 {
namespace {

class PageScrollingTest : public testing::Test {
 protected:
  static Element Box(int32_t id,
                     const PageRect& bounds,
                     const ScrollRange& across,
                     const ScrollRange& down,
                     std::vector<Element> inside) {
    return Make(id, "region", "", std::move(inside)).With([&](PageNode& node) {
      node.bounds = bounds;
      node.scrollable = true;
      node.scroll_x = across;
      node.scroll_y = down;
    });
  }

  static Element At(const PageRect& bounds) {
    return Make(9, "button").With([&](PageNode& node) {
      node.bounds = bounds;
    });
  }

  void Load(const Element& root) {
    ASSERT_EQ(tree_.Apply(WholePage(++sequence_, {MakeFrame("main", root)})),
              PageTree::Outcome::kApplied);
  }

  // Like "scroll-down 1 x3 to 1440", or "".
  std::string Next() {
    const auto move = NextScroll(tree_, tree_.Find("main", 9));
    return move ? move->action + " " + std::to_string(move->box.node->id) +
                      " x" + std::to_string(move->times) + " to " +
                      std::to_string(move->position)
                : "";
  }

  // The page has a view of 800x600 and is scrolled to |across|, |down|.
  std::string NextOnPage(const PageRect& bounds, int across = 0, int down = 0) {
    Load(Box(1, {0, 0, 800, 600}, {across, 0, 1000}, {down, 0, 5000},
             {At(bounds)}));
    return Next();
  }

  uint64_t sequence_ = 0;
  PageTree tree_;
};

TEST_F(PageScrollingTest, LeavesWhatIsInView) {
  EXPECT_EQ(NextOnPage({10, 10, 20, 20}), "");
  EXPECT_EQ(NextOnPage({0, -100, 100, 1000}), "") << "its middle is there";
}

TEST_F(PageScrollingTest, GoesNearestToTheMiddle) {
  // A move is 480 down and 640 across.
  EXPECT_EQ(NextOnPage({0, 600, 20, 20}), "scroll-down 1 x1 to 480");
  EXPECT_EQ(NextOnPage({0, 1900, 20, 20}), "scroll-down 1 x3 to 1440");
  EXPECT_EQ(NextOnPage({0, -1000, 20, 20}, 0, 2000), "scroll-up 1 x3 to 560");
  EXPECT_EQ(NextOnPage({900, 10, 20, 20}), "scroll-right 1 x1 to 640");
  EXPECT_EQ(NextOnPage({-30, 10, 20, 20}, 640, 0), "scroll-left 1 x1 to 0");
}

TEST_F(PageScrollingTest, GoesNoFurtherThanThereIs) {
  EXPECT_EQ(NextOnPage({0, 2000, 20, 20}, 0, 4900), "scroll-down 1 x1 to 5000");
  EXPECT_EQ(NextOnPage({0, 700, 20, 20}, 0, 5000), "");
  EXPECT_EQ(NextOnPage({0, -50, 20, 20}, 0, 0), "");
}

TEST_F(PageScrollingTest, ScrollsTheInnermostBoxFirst) {
  const auto load = [&](const PageRect& bounds) {
    Load(Box(1, {0, 0, 800, 600}, {}, {0, 0, 5000},
             {Box(2, {100, 1500, 200, 200}, {}, {0, 0, 1000}, {At(bounds)})}));
  };
  load({110, 2100, 20, 20});
  EXPECT_EQ(Next(), "scroll-down 2 x3 to 480");
  load({110, 1600, 20, 20});
  EXPECT_EQ(Next(), "scroll-down 1 x3 to 1440");
}

TEST_F(PageScrollingTest, KnowsNoWayWithoutAPlace) {
  Load(Box(1, {0, 0, 800, 600}, {}, {0, 0, 5000}, {Make(9, "button")}));
  EXPECT_EQ(Next(), "");
}

TEST_F(PageScrollingTest, TheStepGoesOnUntilTheElementIsInView) {
  const auto load = [&](int scrolled) {
    Load(Box(1, {0, 0, 800, 600}, {}, {scrolled, 0, 5000},
             {At({0, 1900.0 - scrolled, 20, 20})}));
  };
  const auto step = ScrollIntoView();
  const auto ask = [&] { return step(tree_, tree_.Find("main", 9)); };
  load(0);
  for (int i = 0; i < 3; ++i) {
    const StepResult result = ask();
    ASSERT_TRUE(std::holds_alternative<SendIt>(result));
    EXPECT_TRUE(std::get<SendIt>(result).more);
    EXPECT_EQ(Describe(std::get<SendIt>(result).input), "scroll-down main/1");
  }
  EXPECT_TRUE(std::holds_alternative<AskAgain>(ask()));
  load(960);
  EXPECT_TRUE(std::holds_alternative<AskAgain>(ask()));
  load(1438);
  EXPECT_TRUE(std::holds_alternative<NothingToDo>(ask()));
}

// A frame may be described before the engine knows where it is.
TEST_F(PageScrollingTest, TheStepWaitsForThePlaceOfTheElement) {
  const auto step = ScrollIntoView();
  const auto ask = [&] { return step(tree_, tree_.Find("main", 9)); };
  Load(Box(1, {0, 0, 800, 600}, {}, {0, 0, 5000}, {Make(9, "button")}));
  const StepResult result = ask();
  ASSERT_TRUE(std::holds_alternative<AskAgain>(result));
  EXPECT_EQ(std::get<AskAgain>(result).otherwise, InputError::kNotOnScreen);
  Load(Box(1, {0, 0, 800, 600}, {}, {0, 0, 5000}, {At({0, 1900, 20, 20})}));
  EXPECT_TRUE(std::holds_alternative<SendIt>(ask()));
}

TEST_F(PageScrollingTest, GoesOnFromWhereThePageHasSettled) {
  // A page of 800x600 with a button 1900 down, which goes elsewhere.
  const auto load = [&](int scrolled) {
    Load(Box(1, {0, 0, 800, 600}, {}, {scrolled, 0, 5000},
             {At({0, 1900.0 - scrolled, 20, 20})}));
  };
  const auto step = ScrollIntoView();
  const auto ask = [&] { return step(tree_, tree_.Find("main", 9)); };
  const auto take_moves = [&] {
    int moves = 0;
    StepResult result = ask();
    for (; std::holds_alternative<SendIt>(result); result = ask()) {
      ++moves;
    }
    EXPECT_TRUE(std::holds_alternative<AskAgain>(result));
    return moves;
  };
  load(0);
  EXPECT_EQ(take_moves(), 3);
  load(600);
  EXPECT_TRUE(std::get<AskAgain>(ask()).restart) << "it still moves";
  const auto later = std::get<AskAgain>(ask());
  EXPECT_FALSE(later.restart);
  EXPECT_GT(later.pause.count(), 0);
  later.quiet();
  EXPECT_EQ(take_moves(), 2) << "from there";
  load(1800);
  std::get<AskAgain>(ask()).quiet();
  EXPECT_TRUE(std::holds_alternative<NothingToDo>(ask())) << "it is in view";
}

TEST_F(PageScrollingTest, SendsNoMoreMovesOnceItIsThere) {
  const auto load = [&](int scrolled) {
    Load(Box(1, {0, 0, 800, 600}, {}, {scrolled, 0, 5000},
             {At({0, 5300.0 - scrolled, 20, 20})}));
  };
  const auto step = ScrollIntoView();
  const auto ask = [&] { return step(tree_, tree_.Find("main", 9)); };
  load(0);
  EXPECT_TRUE(std::holds_alternative<SendIt>(ask()));
  load(5000);
  const StepResult result = ask();
  ASSERT_TRUE(std::holds_alternative<AskAgain>(result)) << "10 were planned";
  std::get<AskAgain>(result).quiet();
  EXPECT_TRUE(std::holds_alternative<NothingToDo>(ask()));
}

TEST_F(PageScrollingTest, GivesUpOnAPageThatAlwaysGoesBack) {
  Load(Box(1, {0, 0, 800, 600}, {}, {0, 0, 5000}, {At({0, 700, 20, 20})}));
  const auto step = ScrollIntoView();
  int moves = 0;
  while (true) {
    const StepResult result = step(tree_, tree_.Find("main", 9));
    if (const auto* const later = std::get_if<AskAgain>(&result)) {
      later->quiet();
    } else if (std::holds_alternative<SendIt>(result)) {
      ASSERT_LT(++moves, 100);
    } else {
      ASSERT_TRUE(std::holds_alternative<InputResult>(result));
      EXPECT_EQ(std::get<InputResult>(result).error, InputError::kNotOnScreen);
      break;
    }
  }
  EXPECT_EQ(moves, 6);
}

TEST_F(PageScrollingTest, GivesUpOnAPageThatKeepsGrowing) {
  const auto step = ScrollIntoView();
  int scrolled = 0;
  int moves = 0;
  StepResult result = NothingToDo();
  do {
    // The element stays where it is.
    Load(Box(1, {0, 0, 800, 600}, {}, {scrolled, 0, scrolled + 5000},
             {At({0, 700, 20, 20})}));
    result = step(tree_, tree_.Find("main", 9));
    scrolled += 480;
  } while (std::holds_alternative<SendIt>(result) && ++moves < 10000);
  EXPECT_EQ(moves, 2000);
  ASSERT_TRUE(std::holds_alternative<InputResult>(result));
  EXPECT_EQ(std::get<InputResult>(result).error, InputError::kNotOnScreen);
}

}  // namespace
}  // namespace t1000
