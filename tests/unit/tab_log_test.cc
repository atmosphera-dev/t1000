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
}

TEST(PageLogBatchTest, TellsTheLatestOfEachRequest) {
  PageLogBatch batch;
  batch.Add(Request("r1"), 10);
  batch.Add(Request("r2"), 20);
  batch.Add(Request("r1", 500), 10);
  const Json requests = batch.Take()["requests"];
  ASSERT_EQ(requests.size(), 2u);
  EXPECT_EQ(requests[0], (Json{{"request", "r1"},
                               {"method", "GET"},
                               {"url", "http://a/r1"},
                               {"kind", "fetch"},
                               {"status", 500},
                               {"time_us", 10}}))
      << "and no headers";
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
  batch.Lose(100);
  const Json log = batch.Take();
  EXPECT_EQ(log["messages"].size(), PageLogBatch::kMostMessages + 1);
  EXPECT_EQ(log["messages"].back()["text"], "wrong");
  EXPECT_EQ(log["requests"].size(), PageLogBatch::kMostRequests);
  EXPECT_EQ(log["lost"], 109);
}

class LogFollowerTest : public SessionCommandTest {
 protected:
  void SetUp() override {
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
  static double SystemMs() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
  }
  static int64_t MachineUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }
  void Say(const std::string& text, double time_ms = SystemMs()) {
    Hear("Runtime.consoleAPICalled",
         {{"type", "log"},
          {"timestamp", time_ms},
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

  std::string told_;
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
  // What is this near to it still counts as from under it.
  Say("public", SystemMs() + 1000);
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(Told(), "public ");
}

TEST_F(LogFollowerTest, EndsWithTheTab) {
  const auto follower = Follow(tab_);
  EXPECT_EQ(Told(), "");
  Ask("tab.close", {{"tab", tab_}});
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(Told(), "end ");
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
}

}  // namespace
}  // namespace t1000
