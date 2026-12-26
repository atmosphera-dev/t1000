// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/private_history.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "fake_clock.h"

namespace t1000 {
namespace {

Json HistoryOf(int pages) {
  Json entries = Json::array();
  for (int i = 0; i < pages; ++i) {
    entries.push_back({{"id", i}, {"url", "http://a/"}});
  }
  return {{"currentIndex", pages - 1}, {"entries", std::move(entries)}};
}

ToolsAnswer Done(Json result) {
  ToolsAnswer answer;
  answer.result = std::move(result);
  return answer;
}

TEST(HasOnePageAtMostTest, NeedsAnAnswerThatSaysSo) {
  EXPECT_TRUE(HasOnePageAtMost(Done(HistoryOf(0))));
  EXPECT_TRUE(HasOnePageAtMost(Done(HistoryOf(1))));
  EXPECT_FALSE(HasOnePageAtMost(Done(HistoryOf(2))));
  EXPECT_FALSE(HasOnePageAtMost(Done(Json::object())));
  EXPECT_FALSE(HasOnePageAtMost(Done({{"entries", "none"}})));
  for (const auto state :
       {ToolsAnswer::State::kRefused, ToolsAnswer::State::kNotSent,
        ToolsAnswer::State::kEnded}) {
    ToolsAnswer answer = Done(HistoryOf(1));
    answer.state = state;
    EXPECT_FALSE(HasOnePageAtMost(answer));
  }
}

TEST(ClearHistoryTest, ConfirmsWhatTheHistoryIsLikeAfterwards) {
  FakeClock clock;
  const auto queue = std::make_shared<TaskQueue>(clock.AsClock());
  std::vector<std::string> asked;
  const auto tools =
      ToolsChannel::Create(queue, [&](const std::string& message) {
        asked.push_back(Json::parse(message)["method"]);
        return true;
      });
  std::vector<bool> heard;
  ClearHistory(*tools, [&](bool confirmed) { heard.push_back(confirmed); });
  EXPECT_EQ(asked, (std::vector<std::string>{"Page.resetNavigationHistory",
                                             "Page.getNavigationHistory"}));
  const auto answer = [&](const Json& message) {
    tools->inbox()->OnToolsMessage(message.dump());
    queue->RunDue();
  };
  // A refusal does no harm if there was nothing to remove.
  answer({{"id", 1}, {"error", {{"message", "It cannot be pruned."}}}});
  EXPECT_TRUE(heard.empty());
  answer({{"id", 2}, {"result", HistoryOf(1)}});
  EXPECT_EQ(heard, std::vector<bool>{true});
  ClearHistory(*tools, [&](bool confirmed) { heard.push_back(confirmed); });
  tools->End();
  queue->RunDue();
  EXPECT_EQ(heard, (std::vector<bool>{true, false}));
}

}  // namespace
}  // namespace t1000
