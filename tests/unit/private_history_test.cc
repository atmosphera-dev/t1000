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

using Stage = PrivateHistory::Stage;

Json HistoryWith(const std::vector<std::string>& pages, int at) {
  Json entries = Json::array();
  for (const std::string& url : pages) {
    entries.push_back({{"id", entries.size()}, {"url", url}, {"title", "x"}});
  }
  return {{"currentIndex", at}, {"entries", std::move(entries)}};
}

class PrivateHistoryTest : public testing::Test {
 protected:
  // Answers what was asked, in order, with |history|.
  void Answer(const Json& history) {
    queue_->RunDue();
    for (const Json& command : std::exchange(asked_, {})) {
      const bool asks = command["method"] == "Page.getNavigationHistory";
      resets_ += asks ? 0 : 1;
      channel_->inbox()->OnToolsMessage(Json{
          {"id", command["id"]},
          {"result",
           asks ? history : Json::object()}}.dump());
    }
    queue_->RunDue();
  }

  void Clear(Stage stage) {
    history_->Clear(channel_, stage, [this] { ++cleaned_; });
  }

  FakeClock clock_;
  const std::shared_ptr<TaskQueue> queue_ =
      std::make_shared<TaskQueue>(clock_.AsClock());
  std::vector<Json> asked_;  // Not answered yet.
  int resets_ = 0;
  const std::shared_ptr<ToolsChannel> channel_ =
      ToolsChannel::Create(queue_, [this](const std::string& message) {
        asked_.push_back(Json::parse(message));
        return true;
      });
  const std::shared_ptr<PrivateHistory> history_ = PrivateHistory::Create();
  int cleaned_ = 0;
  const Json one_ = HistoryWith({"a"}, 0);
  const Json two_ = HistoryWith({"a", "b"}, 1);
};

TEST_F(PrivateHistoryTest, KeepsAHistoryThatHasNotChanged) {
  EXPECT_FALSE(history_->is_private());
  history_->Begin(channel_);
  EXPECT_TRUE(history_->is_private());
  Answer(two_);
  Clear(Stage::kBehind);
  Answer(two_);
  EXPECT_TRUE(history_->is_private()) << "there may be more to come";
  // What loads since before the blindfold does no harm.
  Clear(Stage::kLoading);
  Answer(two_);
  EXPECT_FALSE(history_->is_private());
  EXPECT_EQ(cleaned_, 1);
  EXPECT_EQ(resets_, 0);
}

TEST_F(PrivateHistoryTest, FindsAChangeThatNobodyTold) {
  for (const Json& after :
       {HistoryWith({"a", "b", "c"}, 2), HistoryWith({"a", "b"}, 0),
        HistoryWith({"a", "b?private"}, 1)}) {
    cleaned_ = resets_ = 0;
    history_->Begin(channel_);
    Answer(two_);
    Clear(Stage::kOver);
    Answer(after);
    EXPECT_TRUE(history_->is_private()) << after;
    Answer(one_);
    EXPECT_EQ(resets_, 1) << after;
    EXPECT_EQ(cleaned_, 1) << after;
    EXPECT_FALSE(history_->is_private()) << after;
  }
}

TEST_F(PrivateHistoryTest, ClearsWhatHasChanged) {
  history_->Begin(channel_);
  Answer(two_);
  history_->Change();
  Clear(Stage::kLoading);
  Answer(one_);
  EXPECT_EQ(resets_, 1);
  EXPECT_TRUE(history_->is_private()) << "its page gets into the history";
  Clear(Stage::kOver);
  Answer(two_);
  EXPECT_TRUE(history_->is_private()) << "it was refused";
  Clear(Stage::kOver);
  Answer(one_);
  EXPECT_FALSE(history_->is_private());
  EXPECT_EQ(cleaned_, 1);
}

TEST_F(PrivateHistoryTest, AChangeCanBecomeKnownMeanwhile) {
  history_->Begin(channel_);
  Answer(two_);
  Clear(Stage::kOver);
  history_->Change();
  Answer(two_);
  EXPECT_TRUE(history_->is_private());
  Answer(one_);
  EXPECT_FALSE(history_->is_private());
  EXPECT_EQ(resets_, 1);
}

TEST_F(PrivateHistoryTest, WithoutAnAnswerItStaysPrivate) {
  history_->Begin(channel_);
  Clear(Stage::kOver);
  Answer({{"entries", "?"}});
  EXPECT_TRUE(history_->is_private());
  Clear(Stage::kOver);
  queue_->RunDue();
  channel_->End();
  queue_->RunDue();
  EXPECT_TRUE(history_->is_private());
  EXPECT_EQ(cleaned_, 0);
}

// It was not known what there was before.
TEST_F(PrivateHistoryTest, ClearsWhatItCannotCompare) {
  history_->Begin(channel_);
  Answer(Json::object());
  Clear(Stage::kOver);
  Answer(two_);
  Answer(one_);
  EXPECT_EQ(resets_, 1);
  EXPECT_FALSE(history_->is_private());
}

TEST_F(PrivateHistoryTest, OnlyTheLastTryCounts) {
  history_->Begin(channel_);
  Answer(two_);
  Clear(Stage::kOver);
  Clear(Stage::kBehind);
  Answer(two_);
  EXPECT_TRUE(history_->is_private());
  EXPECT_EQ(cleaned_, 0);
}

TEST_F(PrivateHistoryTest, ANewBlindfoldKeepsWhatIsLeftOfTheLast) {
  history_->Begin(channel_);
  Answer(two_);
  history_->Change();
  history_->Begin(channel_);
  Clear(Stage::kOver);
  Answer(one_);
  EXPECT_EQ(resets_, 1);
  EXPECT_FALSE(history_->is_private());
}

TEST_F(PrivateHistoryTest, ANewBlindfoldOvertakesTheAnswerForTheLast) {
  history_->Begin(channel_);
  Answer(two_);
  history_->Change();
  Clear(Stage::kOver);
  history_->Begin(channel_);
  Answer(one_);
  EXPECT_TRUE(history_->is_private()) << "more may come under this one";
  EXPECT_EQ(cleaned_, 0);
}

TEST_F(PrivateHistoryTest, ForgetsATabThatWasEmpty) {
  history_->Begin(channel_);
  history_->Forget();
  Answer(two_);
  EXPECT_FALSE(history_->is_private());
  // The answer from then is not about the next blindfold.
  history_->Begin(channel_);
  Answer(one_);
  Clear(Stage::kOver);
  Answer(one_);
  EXPECT_FALSE(history_->is_private());
  EXPECT_EQ(resets_, 0);
}

TEST(StepsInTest, NeedsAWholeAnswer) {
  ToolsAnswer answer;
  EXPECT_FALSE(StepsIn(answer));
  answer.result = HistoryWith({"a", "b"}, 1);
  const auto steps = StepsIn(answer);
  ASSERT_TRUE(steps);
  EXPECT_FALSE(HasOnePageAtMost(*steps));
  answer.result["entries"][0]["title"] = "another";
  EXPECT_EQ(StepsIn(answer), steps) << "a new title is no step";
  answer.result["entries"][0].erase("id");
  EXPECT_FALSE(StepsIn(answer));
  answer.result = HistoryWith({"a"}, 0);
  EXPECT_TRUE(HasOnePageAtMost(*StepsIn(answer)));
  answer.state = ToolsAnswer::State::kRefused;
  EXPECT_FALSE(StepsIn(answer));
}

}  // namespace
}  // namespace t1000
