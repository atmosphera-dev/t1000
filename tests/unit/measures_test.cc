// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/measures.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

#include "fake_tools.h"

namespace t1000 {
namespace {

using State = ToolsAnswer::State;

TEST(ShiftScoreTest, IsThatOfTheWorstBurst) {
  EXPECT_EQ(ShiftScore({}), 0);
  EXPECT_DOUBLE_EQ(ShiftScore({{100, 0.1, {}}, {1099, 0.2, {}}}), 0.3);
  // A second of rest ends a burst.
  EXPECT_DOUBLE_EQ(ShiftScore({{100, 0.1, {}}, {1100, 0.2, {}}}), 0.2);
  EXPECT_DOUBLE_EQ(ShiftScore({{100, 0.3, {}}, {3000, 0.2, {}}}), 0.3);
  // It begins with its first shift, not with the page.
  EXPECT_DOUBLE_EQ(ShiftScore({{900, 0.1, {}},
                               {1800, 0.1, {}},
                               {2700, 0.1, {}},
                               {3600, 0.1, {}},
                               {4500, 0.1, {}},
                               {5400, 0.1, {}}}),
                   0.6);
  // So does its fifth second, even without any rest.
  std::vector<LayoutShift> shifts;
  for (int i = 0; i < 10; ++i) {
    shifts.push_back({2000 + i * 900.0, 0.1, {}});
  }
  EXPECT_DOUBLE_EQ(ShiftScore(shifts), 0.6);
}

TEST(WorstShiftsTest, SortsAndCuts) {
  const auto worst =
      WorstShifts({{1, 0.1, {"a"}}, {2, 0.3, {"b"}}, {3, 0.2, {"c"}}}, 2);
  ASSERT_EQ(worst.size(), 2u);
  EXPECT_EQ(worst[0].elements.at(0), "b");
  EXPECT_EQ(worst[1].elements.at(0), "c");
}

TEST(BusiestScriptsTest, AddsUpTheRunsOfAFunction) {
  const auto busiest = BusiestScripts({{"/a.js", "one", 30, 1, 0},
                                       {"/a.js", "two", 50, 1, 1},
                                       {"/a.js", "one", 40, 1, 0},
                                       {"/b.js", "one", 10, 1, 2}},
                                      2);
  ASSERT_EQ(busiest.size(), 2u);
  EXPECT_EQ(busiest[0].name, "one");
  EXPECT_EQ(busiest[0].ms, 70);
  EXPECT_EQ(busiest[0].times, 2);
  EXPECT_EQ(busiest[1].name, "two");
}

class MeasurePageTest : public testing::Test {
 protected:
  void SetUp() override {
    MeasurePage(tools_.queue, tools_.channel,
                [this](State state, const PageMeasures& page) {
                  EXPECT_FALSE(state_) << "told twice";
                  state_ = state;
                  measures_ = page;
                });
  }
  // Up to the question to the page.
  void EnterPage() {
    tools_.Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
    EXPECT_EQ(tools_.Method(), "Page.createIsolatedWorld");
    EXPECT_EQ(tools_.Parameters()["frameId"], "F");
    tools_.Answer({{"executionContextId", 7}});
    EXPECT_EQ(tools_.Parameters()["contextId"], 7);
  }

  // The page answers, with this as its largest paint.
  void Say(const std::string& largest, bool is_settled) {
    tools_.Answer({{"result",
                    {{"value",
                      {{"settled", is_settled},
                       {"largest", {{"at", 40}, {"element", largest}}}}}}}});
    tools_.Answer(Json::object());
    tools_.Answer({{"metrics", Json::parse(R"([
        {"name": "JSHeapUsedSize", "value": 4096}])")}});
  }

  FakeTools tools_;
  std::optional<State> state_;
  PageMeasures measures_;
};

TEST_F(MeasurePageTest, ReadsWhatThePageKnows) {
  EnterPage();
  tools_.Answer({{"result", {{"value", Json::parse(R"({
      "firstByte": 5, "ready": 20.5, "loaded": 0, "firstPaint": 30,
      "largest": {"at": 40, "element": "h1", "url": ""},
      "shifts": [{"at": 50, "score": 0.25, "elements": ["div#a", 3]}],
      "blocked": 70,
      "scripts": [{"url": "/a.js", "name": "work", "ms": 120, "function": 0},
                  {"url": "/a.js", "name": "work", "ms": 30, "function": 1},
                  {"url": "/a.js", "name": "work", "ms": 10, "function": 0}],
      "elements": 12})")}}}});
  EXPECT_EQ(tools_.Method(), "Performance.enable");
  tools_.Answer(Json::object());
  tools_.Answer({{"metrics", Json::parse(R"([
      {"name": "Nodes", "value": 1}, {"name": "JSHeapUsedSize", "value": 4096}
      ])")}});
  EXPECT_TRUE(tools_.IsIdle()) << "somebody else may still need it";
  EXPECT_EQ(state_, State::kDone);
  EXPECT_EQ(measures_.first_byte_ms, 5);
  EXPECT_EQ(measures_.ready_ms, 20.5);
  EXPECT_FALSE(measures_.loaded_ms) << "it is still loading";
  EXPECT_EQ(measures_.first_paint_ms, 30);
  ASSERT_TRUE(measures_.largest_paint);
  EXPECT_EQ(measures_.largest_paint->element, "h1");
  EXPECT_EQ(measures_.shift_score, 0.25);
  ASSERT_EQ(measures_.shifts.size(), 1u);
  EXPECT_EQ(measures_.shifts[0].elements, std::vector<std::string>{"div#a"});
  EXPECT_EQ(measures_.blocked_ms, 70);
  // Two whose addresses differ only in what is cut.
  ASSERT_EQ(measures_.scripts.size(), 2u);
  EXPECT_EQ(measures_.scripts[0].name, "work");
  EXPECT_EQ(measures_.scripts[0].ms, 130);
  EXPECT_EQ(measures_.scripts[1].ms, 30);
  EXPECT_EQ(measures_.script_memory, 4096);
  EXPECT_EQ(measures_.elements, 12u);
}

// Of a page that has just painted this.
TEST_F(MeasurePageTest, WaitsUntilTheLargestPaintStays) {
  EnterPage();
  Say("p", false);
  EXPECT_FALSE(state_);
  EXPECT_TRUE(tools_.IsIdle());
  tools_.Pass(std::chrono::milliseconds(50));
  EXPECT_EQ(tools_.Parameters()["contextId"], 7);
  Say("h1", false);
  tools_.Pass(std::chrono::milliseconds(50));
  EXPECT_FALSE(state_);
  Say("h1", true);
  EXPECT_EQ(state_, State::kDone);
  EXPECT_EQ(measures_.largest_paint->element, "h1");
  tools_.Pass(std::chrono::seconds(2));
  EXPECT_TRUE(tools_.IsIdle());
}

TEST_F(MeasurePageTest, DoesNotWaitForLongAlsoIfThePageIsBusy) {
  EnterPage();
  Say("p", false);
  tools_.Pass(std::chrono::milliseconds(50));
  Say("h1", false);
  tools_.Pass(std::chrono::milliseconds(50));
  EXPECT_FALSE(tools_.IsIdle()) << "and this has no answer";
  tools_.Pass(std::chrono::milliseconds(899));
  EXPECT_FALSE(state_);
  tools_.Pass(std::chrono::milliseconds(1));
  EXPECT_EQ(state_, State::kDone);
  EXPECT_EQ(measures_.largest_paint->element, "h1");
  EXPECT_EQ(measures_.script_memory, 4096);
  tools_.Answer({{"result", {{"type", "object"}}}});  // Too late.
}

TEST_F(MeasurePageTest, SaysIfThePageHasGone) {
  EnterPage();
  tools_.Refuse("Cannot find context with specified id");
  EXPECT_EQ(state_, State::kRefused);
}

TEST_F(MeasurePageTest, SaysIfItsScriptFailed) {
  EnterPage();
  tools_.Answer({{"result", {{"type", "object"}}},
                 {"exceptionDetails", {{"text", "Uncaught"}}}});
  EXPECT_EQ(state_, State::kRefused);
}

TEST_F(MeasurePageTest, SaysIfTheToolsHaveEnded) {
  tools_.channel->End();
  tools_.queue->RunDue();
  EXPECT_EQ(state_, State::kEnded);
}

}  // namespace
}  // namespace t1000
