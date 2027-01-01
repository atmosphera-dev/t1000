// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/tab_log.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "session_command_test.h"

namespace t1000 {
namespace {

ConsoleMessage Message(const std::string& text,
                       ConsoleLevel level = ConsoleLevel::kInfo) {
  ConsoleMessage message;
  message.text = text;
  message.level = level;
  message.url = "http://a/app.js";
  message.line = 3;
  return message;
}

NetworkRequest Request(const std::string& handle, int status = 0) {
  NetworkRequest request;
  request.handle = handle;
  request.method = "GET";
  request.url = "http://a/" + handle;
  request.kind = "fetch";
  request.is_pending = status == 0;
  request.status = status;
  request.sent = {{"cookie", "a=1"}};
  return request;
}

TEST(PageLogBatchTest, PutsEqualMessagesTogether) {
  PageLogBatch batch;
  EXPECT_TRUE(batch.empty());
  batch.Add(Message("one"), 10);
  batch.Add(Message("two", ConsoleLevel::kError), 20);
  batch.Add(Message("one"), 30);
  EXPECT_FALSE(batch.empty());
  EXPECT_EQ(batch.Take(), (Json{{"messages",
                                 {{{"level", "info"},
                                   {"text", "one"},
                                   {"at", "http://a/app.js:3"},
                                   {"count", 2},
                                   {"time_us", 10}},
                                  {{"level", "error"},
                                   {"text", "two"},
                                   {"at", "http://a/app.js:3"},
                                   {"time_us", 20}}}}}));
  EXPECT_TRUE(batch.empty());
  batch.Add(Message("one"), 40);
  EXPECT_EQ(batch.Take()["messages"][0]["time_us"], 40);
  // What led to them may be something else if there is time in between.
  batch.Add(Message("one"), PageLogBatch::kTogetherUs - 1);
  batch.Add(Message("one"), PageLogBatch::kTogetherUs);
  EXPECT_EQ(batch.Take()["messages"].size(), 2u);
}

TEST(PageLogBatchTest, TellsWhetherTheTabIsHeard) {
  PageLogBatch batch;
  batch.Listen(false, 10);
  EXPECT_FALSE(batch.empty());
  batch.Listen(true, 20);
  EXPECT_EQ(batch.Take(), (Json{{"listening",
                                 {{{"on", false}, {"time_us", 10}},
                                  {{"on", true}, {"time_us", 20}}}}}));
}

TEST(PageLogBatchTest, TellsTheLatestOfEachRequest) {
  PageLogBatch batch;
  batch.Add(Request("r1"), 10);
  batch.Add(Request("r2"), 20);
  NetworkRequest completed = Request("r1", 500);
  completed.bytes = 74;
  batch.Add(completed, 10);
  const Json requests = batch.Take()["requests"];
  ASSERT_EQ(requests.size(), 2u);
  EXPECT_EQ(requests[0], (Json{{"request", "r1"},
                               {"method", "GET"},
                               {"url", "http://a/r1"},
                               {"kind", "fetch"},
                               {"status", 500},
                               {"transferred", 74},
                               {"time_us", 10}}))
      << "and no bytes or headers";
  EXPECT_EQ(requests[1]["pending"], true);
}

TEST(PageLogBatchTest, HasRoomForErrorsAlsoInAFlood) {
  PageLogBatch batch;
  for (size_t i = 0; i < PageLogBatch::kMostMessages + 7; ++i) {
    batch.Add(Message(std::to_string(i)), 1);
  }
  batch.Add(Message("wrong", ConsoleLevel::kError), 2);
  for (size_t i = 0; i < PageLogBatch::kMostRequests + 2; ++i) {
    batch.Add(Request("r" + std::to_string(i)), 1);
  }
  batch.Add(Request("failed", 500), 1);
  for (int i = 0; i < 3 + static_cast<int>(PageLogBatch::kMostMessages); ++i) {
    batch.Add(Message("e" + std::to_string(i), ConsoleLevel::kError), 3);
  }
  batch.Lose(100, 4);
  const Json log = batch.Take();
  EXPECT_EQ(log["messages"].size(), 2 * PageLogBatch::kMostMessages);
  EXPECT_EQ(log["messages"][PageLogBatch::kMostMessages]["text"], "wrong");
  EXPECT_EQ(log["requests"].size(), PageLogBatch::kMostRequests);
  // Two of the requests have not ended, so they may come again.
  EXPECT_EQ(log["lost"], Json::array({{{"messages", 11},
                                       {"errors", 4},
                                       {"requests", 1},
                                       {"failed", 1},
                                       {"unknown", 100},
                                       {"time_us", 1}}}));
  const std::string again = "r" + std::to_string(PageLogBatch::kMostRequests);
  batch.Add(Request(again, 200), 1);
  EXPECT_FALSE(batch.Take().contains("lost"));
  batch.Finish();
  EXPECT_EQ(batch.Take(),
            (Json{{"lost", {{{"requests", 1}, {"time_us", 1}}}}}));
}

TEST(PageLogBatchTest, SaysWhenSomethingWasLost) {
  PageLogBatch batch;
  batch.Lose(1, 250'000);
  batch.Lose(2, 299'000);
  batch.Lose(4, 300'000);
  EXPECT_EQ(batch.Take()["lost"],
            (Json{{{"unknown", 3}, {"time_us", 250'000}},
                  {{"unknown", 4}, {"time_us", 300'000}}}));
}

// A plugin may hang for as long as it wants.
TEST(PageLogBatchTest, KeepsOnlySoManyTimesOfLosses) {
  PageLogBatch batch;
  const auto most = static_cast<int64_t>(PageLogBatch::kMostLostTimes);
  for (int64_t i = 0; i < 10 * most; ++i) {
    batch.Lose(1, i * PageLogBatch::kLostTogetherUs);
  }
  const Json lost = batch.Take()["lost"];
  ASSERT_EQ(lost.size(), PageLogBatch::kMostLostTimes);
  EXPECT_EQ(lost[0]["unknown"], 1);
  EXPECT_EQ(lost.back()["unknown"], 9 * most + 1) << "all are counted";
  EXPECT_EQ(lost.back()["time_us"], (most - 1) * PageLogBatch::kLostTogetherUs);
}

TEST(PageLogBatchTest, CountsARequestThatWaitsForRoomOnce) {
  PageLogBatch batch;
  for (size_t i = 0; i < 2 * PageLogBatch::kMostRequests; ++i) {
    batch.Add(Request("r" + std::to_string(i)), 1);
  }
  const std::string last =
      "r" + std::to_string(2 * PageLogBatch::kMostRequests - 1);
  NetworkRequest failing = Request(last, 500);
  failing.is_pending = true;
  batch.Add(failing, 1);
  batch.Add(Request(last, 500), 1);
  EXPECT_EQ(batch.Take()["lost"],
            Json::array({{{"requests", 1}, {"failed", 1}, {"time_us", 1}}}));
}

class LogFollowerTest : public SessionCommandTest {
 protected:
  void SetUp() override {
    // However long the test takes, what a page says now is said now.
    *system_time_ms = [this] { return system_ms_; };
    OpenTab();
    tools().refuses_tools = false;
  }
  FakeEngineSession& tools() { return *engine->sessions.at(0); }

  std::shared_ptr<LogFollower> Follow(const std::string& tab) {
    auto follower = std::make_shared<LogFollower>(
        services, tab, [this](const std::optional<Json>& log) {
          if (!log) {
            told_ += "end ";
            return;
          }
          for (const char* const part : {"messages", "requests"}) {
            for (const Json& each : log->value(part, Json::array())) {
              told_ += each.value("text", each.value("url", "")) + " ";
              times_.push_back(each["time_us"]);
            }
          }
          for (const Json& each : log->value("listening", Json::array())) {
            heard_ += each["on"] == true ? "on " : "off ";
          }
          if (log->contains("lost")) {
            told_ += "lost " + ToText((*log)["lost"]) + " ";
          }
        });
    follower->Start();
    Run();
    return follower;
  }
  void Hear(const std::string& method, const Json& parameters) {
    tools().tools.at(1).back()->OnToolsMessage(
        ToText({{"method", method}, {"params", parameters}}));
    Run();
  }
  // Answers all that the tools were asked since the last time.
  void AnswerAll() {
    const std::vector<std::string> asked = tools().tools_commands.at(1);
    for (; answered_ < asked.size(); ++answered_) {
      tools().tools.at(1).back()->OnToolsMessage(
          ToText({{"id", Json::parse(asked[answered_])["id"]},
                  {"result", Json::object()}}));
    }
    Run();
  }
  double SystemMs() const { return system_ms_; }
  // The same moment on the clock of the machine.
  int64_t MachineUs() const { return machine_us_; }
  void Say(const std::string& text, std::optional<double> time_ms = {}) {
    Hear("Runtime.consoleAPICalled",
         {{"type", "log"},
          {"timestamp", time_ms.value_or(SystemMs())},
          {"args", {{{"type", "string"}, {"value", text}}}}});
  }
  std::string Told() { return std::exchange(told_, ""); }
  int64_t TimesAsked(const std::string& method) {
    const auto& asked = tools().tools_commands[1];
    return std::count_if(
        asked.begin(), asked.end(), [&](const std::string& each) {
          return each.find("\"" + method + "\"") != std::string::npos;
        });
  }

  const double system_ms_ =
      std::chrono::duration<double, std::milli>(
          std::chrono::system_clock::now().time_since_epoch())
          .count();
  const int64_t machine_us_ =
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count();
  std::string told_;
  std::string heard_;
  std::vector<int64_t> times_;
  size_t answered_ = 0;
};

TEST_F(LogFollowerTest, TellsWhatThePageSaysAndLoads) {
  EXPECT_EQ(TimesAsked("Runtime.enable"), 0);
  const auto follower = Follow(tab_);
  EXPECT_EQ(TimesAsked("Runtime.enable"), 1);
  AnswerAll();
  Say("hello", SystemMs() - 5000);
  Hear("Network.requestWillBeSent",
       {{"requestId", "1"},
        {"wallTime", SystemMs() / 1000},
        {"request", {{"url", "http://a/x"}, {"method", "GET"}}}});
  EXPECT_EQ(Told(), "") << "it gathers";
  Pass(LogFollower::kGather);
  EXPECT_EQ(heard_, "on ");
  EXPECT_EQ(Told(), "hello http://a/x ");
  EXPECT_NEAR(static_cast<double>(MachineUs() - times_.at(0)), 5e6, 1e6);
  EXPECT_NEAR(static_cast<double>(MachineUs() - times_.at(1)), 0, 1e6);
  // Nothing before the plugin has dealt with that.
  Say("again");
  Pass(std::chrono::seconds(5));
  EXPECT_EQ(Told(), "");
  follower->Taken();
  Pass(LogFollower::kGather);
  EXPECT_EQ(Told(), "again ");
  follower->Taken();
  Say("bye");
  follower->End();
  follower->End();
  EXPECT_EQ(Told(), "bye end ");
  Say("too late");
  Pass(std::chrono::seconds(5));
  EXPECT_EQ(Told(), "");
}

TEST_F(LogFollowerTest, TellsNothingFromUnderABlindfold) {
  GoTo("Shop");
  const auto follower = Follow(tab_);
  AnswerAll();
  Blindfold(true, kPerson);
  Say("hunter2");
  Hear("Network.requestWillBeSent",
       {{"requestId", "1"},
        {"wallTime", SystemMs() / 1000},
        {"request", {{"url", "http://a/hunter2"}, {"method", "GET"}}}});
  Blindfold(false, kPerson);
  AnswerAll();
  Say("late hunter2");
  Hear("Network.loadingFinished", {{"requestId", "1"}});
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(Told(), "");
  EXPECT_EQ(heard_, "on ");
  follower->Taken();
  // What is this near to it still counts as from under it.
  Say("public", SystemMs() + 1000);
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(Told(), "public ");
}

TEST_F(LogFollowerTest, EndsWithTheTab) {
  const auto follower = Follow(tab_);
  EXPECT_EQ(Told(), "");
  AnswerAll();
  Ask("tab.close", {{"tab", tab_}});
  tools().tools.at(1).back()->OnToolsClosed();
  Run();
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(Told(), "end ");
  EXPECT_EQ(heard_, "on ") << "that it closes is no news";
  Follow(tab_);
  EXPECT_EQ(Told(), "end ");
}

TEST_F(LogFollowerTest, MayEndBeforeItHasBegun) {
  auto follower = std::make_shared<LogFollower>(
      services, tab_, [this](const std::optional<Json>& log) {
        told_ += log ? "log " : "end ";
      });
  follower->Start();
  follower->End();
  Run();
  AnswerAll();
  Say("hello");
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(Told(), "end ");
}

// A message was too long for the tools, so they ended.
TEST_F(LogFollowerTest, ListensAgainToTheNextPage) {
  const auto follower = Follow(tab_);
  AnswerAll();
  Say("one");
  tools().tools.at(1).back()->OnToolsClosed();
  Run();
  answered_ = tools().tools_commands[1].size() - 1;  // To the new tools.
  AnswerAll();
  EXPECT_EQ(TimesAsked("Runtime.enable"), 1);
  Hear("Page.frameNavigated", {{"frame", {{"id", "F"}, {"loaderId", "L"}}}});
  EXPECT_EQ(TimesAsked("Runtime.enable"), 2);
  AnswerAll();
  Pass(LogFollower::kGather);
  EXPECT_EQ(heard_, "on off on ");
  // One that comes later hears how it is.
  heard_.clear();
  const auto late = Follow(tab_);
  Pass(LogFollower::kGather);
  EXPECT_EQ(heard_, "on ");
}

TEST_F(LogFollowerTest, SaysThatTheBrowserRefuses) {
  tools().refuses_tools = true;
  const auto follower = Follow(tab_);
  Pass(LogFollower::kGather);
  EXPECT_EQ(heard_, "off ");
}

// Read from the clocks once more, it would be a little different.
TEST_F(LogFollowerTest, ARequestAlwaysBeganAtTheSameTime) {
  const auto follower = Follow(tab_);
  AnswerAll();
  Hear("Network.requestWillBeSent",
       {{"requestId", "1"},
        {"wallTime", SystemMs() / 1000},
        {"request", {{"url", "http://a/x"}, {"method", "GET"}}}});
  Pass(LogFollower::kGather);
  follower->Taken();
  for (int i = 0; i < 20; ++i) {
    Hear("Network.responseReceived",
         {{"requestId", "1"}, {"response", {{"status", 500 + i}}}});
    Pass(LogFollower::kGather);
    follower->Taken();
  }
  ASSERT_GE(times_.size(), 3u);
  EXPECT_EQ(std::count(times_.begin(), times_.end(), times_[0]),
            static_cast<int64_t>(times_.size()));
}

}  // namespace
}  // namespace t1000
