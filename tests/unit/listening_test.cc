// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/listening.h"

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "fake_tools.h"

namespace t1000 {
namespace {

using Strings = std::vector<std::string>;

double SystemMs() {
  return std::chrono::duration<double, std::milli>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

class PageListeningTest : public testing::Test {
 protected:
  void Start(const std::string& name = "ready") {
    listening_->Start(tools_.channel, [this, name] { log_.push_back(name); });
  }
  // The browser has turned everything on.
  void TurnOn() {
    EXPECT_EQ(tools_.Method(), "Page.getFrameTree");
    tools_.Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
    EXPECT_EQ(tools_.Method(), "Runtime.enable");
    tools_.Answer(Json::object());
    EXPECT_EQ(tools_.Method(), "Network.enable");
    tools_.Answer(Json::object());
    EXPECT_EQ(tools_.Method(), "Log.enable");
    tools_.Answer(Json::object());
  }
  void Tell(const std::string& method, const Json& parameters) {
    listening_->OnEvent({method, parameters, tells_private_, 1000});
  }
  void LogObject(const std::string& id) {
    Tell("Runtime.consoleAPICalled",
         {{"args",
           {{{"type", "string"}, {"value", id}},
            {{"type", "object"}, {"objectId", id}}}}});
  }
  void Say(const std::string& method) { Tell(method, Json::object()); }

  FakeTools tools_;
  Strings log_;
  const std::shared_ptr<PageListening> listening_ =
      std::make_shared<PageListening>(
          PageListening::Surroundings{
              [this](const std::string& frame) {
                log_.push_back("in " + frame);
              },
              [this](const ToolsEvent& event) {
                const Json& parameters = event.parameters;
                log_.push_back(parameters.contains("args")
                                   ? parameters["args"]
                                         .back()
                                         .value("preview", Json("?"))
                                         .dump()
                                   : event.method);
              },
              [this](uint64_t count) {
                log_.push_back("lost " + std::to_string(count));
              },
              [this](double) { return had_blindfold_since_; },
              [this](bool is_on, double since_ms) {
                changes_ += is_on ? "on " : "off ";
                since_ms_ = since_ms;
              }},
          50'000);
  bool tells_private_ = false;
  bool had_blindfold_since_ = false;
  std::string changes_;
  double since_ms_ = 0;
};

TEST_F(PageListeningTest, HearsNothingBeforeItStarts) {
  Say("Log.entryAdded");
  EXPECT_TRUE(log_.empty());
  Start("one");
  Start("two");
  Say("Log.entryAdded");
  EXPECT_TRUE(log_.empty());
  TurnOn();
  EXPECT_EQ(log_, (Strings{"in F", "Log.entryAdded", "one", "two"}));
  Say("Other.thing");
  Start("three");
  EXPECT_EQ(log_, (Strings{"in F", "Log.entryAdded", "one", "two",
                           "Other.thing", "three"}));
  EXPECT_TRUE(tools_.IsIdle());
}

// A page may say a lot before the browser has turned everything on.
TEST_F(PageListeningTest, HoldsOnlySoMuchWhileItStarts) {
  const auto say_much = [this](const std::string& method) {
    Tell(method, {{"text", std::string(20'000, 'x')}});
  };
  Start();
  say_much("one");
  Tell("Page.frameNavigated", {{"frame", {{"id", "F"}}}});
  Tell("Runtime.executionContextCreated",
       {{"context", {{"auxData", {{"isDefault", true}, {"frameId", "F"}}}}}});
  for (const char* method : {"two", "three", "four", "five"}) {
    say_much(method);
  }
  TurnOn();
  EXPECT_EQ(log_, (Strings{"in F", "lost 1", "Page.frameNavigated",
                           "Runtime.executionContextCreated", "lost 2", "four",
                           "five", "ready"}));
}

TEST_F(PageListeningTest, DoesNotSayThatPrivateOnesWereLost) {
  Start();
  tells_private_ = true;
  Say("secret");
  tells_private_ = false;
  Say("small");
  Tell("large", {{"text", std::string(100'000, 'x')}});
  TurnOn();
  EXPECT_EQ(log_, (Strings{"in F", "lost 1", "large", "ready"}));
}

// It may begin while the browser still answers.
TEST_F(PageListeningTest, TakesNoContentFromUnderABlindfold) {
  Start();
  LogObject("A");
  TurnOn();
  had_blindfold_since_ = true;
  tools_.Answer({{"result", {{"preview", "secret"}}}});
  EXPECT_EQ(log_, (Strings{"in F", "\"?\"", "ready"}));
}

TEST_F(PageListeningTest, HoldsALastOneOfAnySize) {
  Start();
  Say("small");
  Tell("large", {{"text", std::string(100'000, 'x')}});
  TurnOn();
  EXPECT_EQ(log_, (Strings{"in F", "lost 1", "large", "ready"}));
}

TEST_F(PageListeningTest, PassesOnWhatItHeldIfItCannotStart) {
  Start();
  Say("Log.entryAdded");
  tools_.channel->End();
  tools_.queue->RunDue();
  listening_->OnToolsEnded();
  EXPECT_EQ(log_, (Strings{"in ", "Log.entryAdded", "ready"}));
  EXPECT_TRUE(listening_->has_stopped());
}

TEST_F(PageListeningTest, AsksForTheContentOfOldObjects) {
  Start();
  LogObject("A");
  Say("Log.entryAdded");
  LogObject("B");
  TurnOn();
  EXPECT_EQ(log_, Strings{"in F"});
  EXPECT_EQ(tools_.Method(), "Runtime.callFunctionOn");
  EXPECT_EQ(tools_.Parameters()["objectId"], "A");
  EXPECT_EQ(tools_.Parameters()["generatePreview"], true);
  tools_.Answer({{"result", {{"preview", "content"}}}});
  Say("Later.thing");
  EXPECT_EQ(tools_.Parameters()["objectId"], "B");
  tools_.Refuse();  // It is gone.
  EXPECT_EQ(log_, (Strings{"in F", "\"content\"", "Log.entryAdded", "\"?\"",
                           "Later.thing", "ready"}));
  EXPECT_EQ(tools_.Method(), "Runtime.releaseObjectGroup");
}

TEST_F(PageListeningTest, DoesNotAskForTooManyOldObjects) {
  Start();
  for (size_t i = 0; i < PageListening::kMostObjects + 9; ++i) {
    LogObject("A");
  }
  TurnOn();
  size_t asked = 0;
  while (tools_.Method() == "Runtime.callFunctionOn") {
    ++asked;
    tools_.Answer(Json::object());
  }
  EXPECT_EQ(asked, PageListening::kMostObjects);
  EXPECT_EQ(log_.size(), PageListening::kMostObjects + 11);
}

TEST_F(PageListeningTest, TriesAgainIfTheBrowserRefuses) {
  Start();
  for (int i = 0; i < 4; ++i) {
    tools_.Refuse();
  }
  EXPECT_EQ(log_, (Strings{"in ", "ready"}));
  EXPECT_FALSE(listening_->has_stopped());
  EXPECT_EQ(changes_, "off ");
  log_.clear();
  Start();
  TurnOn();
  EXPECT_EQ(log_, (Strings{"in F", "ready"}));
  EXPECT_EQ(changes_, "off on ");
}

TEST_F(PageListeningTest, WaitsForTheNextPageAfterABreak) {
  listening_->OnToolsEnded();
  EXPECT_FALSE(listening_->has_stopped());
  Start();
  TurnOn();
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  const double before_last_ms = SystemMs();
  Say("Log.entryAdded");
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  const double before_end_ms = SystemMs();
  listening_->OnToolsEnded();
  EXPECT_TRUE(listening_->has_stopped());
  // What it heard last is where the gap begins.
  EXPECT_GE(since_ms_, before_last_ms);
  EXPECT_LT(since_ms_, before_end_ms);
  log_.clear();
  Start("no use");
  EXPECT_TRUE(tools_.IsIdle());
  Say("Log.entryAdded");
  Tell("Page.frameNavigated", {{"frame", {{"id", "G"}, {"parentId", "F"}}}});
  EXPECT_TRUE(listening_->has_stopped());
  EXPECT_EQ(log_, Strings{"no use"});
  Tell("Page.frameNavigated", {{"frame", {{"id", "F"}}}});
  EXPECT_FALSE(listening_->has_stopped());
  Start();
  TurnOn();
  EXPECT_EQ(log_, (Strings{"no use", "Page.frameNavigated", "in F", "ready"}));
  EXPECT_EQ(changes_, "on off on ");
}

TEST_F(PageListeningTest, DoesNotSayWhenItHeardSomethingPrivate) {
  Start();
  TurnOn();
  Say("Log.entryAdded");
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  const double before_private_ms = SystemMs();
  tells_private_ = true;
  Say("Log.entryAdded");
  listening_->OnToolsEnded();
  EXPECT_LT(since_ms_, before_private_ms);
}

TEST_F(PageListeningTest, ABreakWhileItStartsLosesNothing) {
  Start();
  Say("Log.entryAdded");
  listening_->OnToolsEnded();
  EXPECT_EQ(log_, (Strings{"Log.entryAdded", "ready"}));
  EXPECT_TRUE(listening_->has_stopped());
}

}  // namespace
}  // namespace t1000
