// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/console.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace t1000 {
namespace {

using Strings = std::vector<std::string>;

constexpr double kPrivateTime = 5;

class PageConsoleTest : public testing::Test {
 protected:
  PageConsoleTest() { console_.SetMainFrame("F"); }

  void Hear(const std::string& method, const Json& parameters) {
    console_.Hear({method, parameters, told_under_blindfold_, 1000});
  }
  void Log(const std::string& text,
           const std::string& type = "log",
           double time = 1000) {
    Hear("Runtime.consoleAPICalled",
         {{"type", type},
          {"timestamp", time},
          {"args", {{{"type", "string"}, {"value", text}}}},
          {"stackTrace",
           {{"callFrames",
             {{{"url", "http://a/app.js"},
               {"lineNumber", 9},
               {"columnNumber", 4}}}}}}});
  }
  void MakeContext(const std::string& frame = "F", bool is_default = true) {
    Hear("Runtime.executionContextCreated",
         {{"context",
           {{"auxData", {{"frameId", frame}, {"isDefault", is_default}}}}}});
  }
  void Navigate() { Hear("Page.frameNavigated", {{"frame", {{"id", "F"}}}}); }

  // As "2 text x3".
  Strings Read(const ConsoleQuery& query = {}) const {
    Strings texts;
    for (const ConsoleMessage& message : console_.Read(query).messages) {
      texts.push_back(
          std::to_string(message.number) + " " + message.text +
          (message.count > 1 ? " x" + std::to_string(message.count) : ""));
    }
    return texts;
  }

  bool told_under_blindfold_ = false;
  PageConsole console_{[](double time) { return time == kPrivateTime; }};
};

TEST_F(PageConsoleTest, TellsAnObserverOfEachThatIsNotPrivate) {
  Strings heard;
  console_.Observe([&](const ConsoleMessage& message, double time_ms) {
    EXPECT_EQ(message.count, 1);
    heard.push_back(message.text + " " + std::to_string(int(time_ms)));
  });
  Log("one", "log", 1);
  Log("one", "log", 2);
  Log("secret", "log", kPrivateTime);
  told_under_blindfold_ = true;
  Log("late", "log", 3);
  EXPECT_EQ(heard, (Strings{"one 1", "one 2"}));
}

TEST_F(PageConsoleTest, KeepsWhatThePageSays) {
  Log("one");
  Log("two", "error");
  const ConsoleAnswer answer = console_.Read({});
  ASSERT_EQ(answer.messages.size(), 2u);
  EXPECT_EQ(answer.messages[0].level, ConsoleLevel::kInfo);
  EXPECT_EQ(answer.messages[0].url, "http://a/app.js");
  EXPECT_EQ(answer.messages[0].line, 10);
  EXPECT_EQ(answer.messages[0].column, 5);
  EXPECT_EQ(answer.messages[1].level, ConsoleLevel::kError);
  EXPECT_EQ(answer.last, 2u);
}

// The clock of a page may be wrong.
TEST_F(PageConsoleTest, WhatIsToldUnderABlindfoldIsPrivateAtAnyTime) {
  told_under_blindfold_ = true;
  Log("secret");
  told_under_blindfold_ = false;
  Log("public");
  EXPECT_EQ(Read(), Strings{"1 public"});
}

TEST_F(PageConsoleTest, ReadsErrorsAndTheBrowsersOwnMessages) {
  Hear("Runtime.exceptionThrown",
       {{"timestamp", 1000},
        {"exceptionDetails",
         {{"text", "Uncaught (in promise)"},
          {"url", "http://a/"},
          {"lineNumber", 1},
          {"columnNumber", 2},
          {"exception",
           {{"type", "object"},
            {"subtype", "error"},
            {"description", "TypeError: no\n    at http://a/:2:3"}}}}}});
  Hear("Log.entryAdded", {{"entry",
                           {{"level", "error"},
                            {"text", "Failed to load resource"},
                            {"url", "http://a/x.png"},
                            {"timestamp", 1000}}}});
  const ConsoleAnswer answer = console_.Read({ConsoleLevel::kError});
  ASSERT_EQ(answer.messages.size(), 2u);
  EXPECT_EQ(answer.messages[0].text, "Uncaught (in promise) TypeError: no");
  EXPECT_EQ(answer.messages[0].line, 2);
  EXPECT_EQ(answer.messages[0].column, 3);
  EXPECT_EQ(answer.messages[1].text, "Failed to load resource");
  EXPECT_EQ(answer.messages[1].url, "http://a/x.png");
  EXPECT_EQ(answer.messages[1].line, 0);
}

TEST_F(PageConsoleTest, CountsEqualOnes) {
  Log("a");
  Log("b");
  Log("a");
  Log("a", "warning");
  EXPECT_EQ(Read(), (Strings{"2 b", "3 a x2", "4 a"}));
  EXPECT_EQ(Read({ConsoleLevel::kDebug, 2}), (Strings{"3 a x2", "4 a"}));
}

TEST_F(PageConsoleTest, LeavesOutWhatIsLessImportant) {
  Log("a", "debug");
  Log("b", "log");
  Log("c", "warning");
  Log("d", "assert");
  Log("e", "clear");
  EXPECT_EQ(Read({ConsoleLevel::kWarning}),
            (Strings{"3 c", "4 Assertion failed: d"}));
  EXPECT_EQ(Read({ConsoleLevel::kError}), (Strings{"4 Assertion failed: d"}));
}

TEST_F(PageConsoleTest, BeginsAnewWithEachPage) {
  Log("a");
  // The page tells first, and then the browser.
  MakeContext();
  Log("b");
  Navigate();
  Log("c");
  EXPECT_EQ(Read(), (Strings{"2 b", "3 c"}));
  EXPECT_EQ(Read({ConsoleLevel::kDebug, 1}), (Strings{"2 b", "3 c"}));
  // The other way round.
  Navigate();
  MakeContext();
  Log("d");
  EXPECT_EQ(Read(), (Strings{"4 d"}));
  EXPECT_EQ(Read({ConsoleLevel::kDebug, 2}), (Strings{"3 c", "4 d"}));
  // Neither a frame nor a world of its own is a new page.
  MakeContext("G");
  MakeContext("F", false);
  EXPECT_EQ(Read(), (Strings{"4 d"}));
}

TEST_F(PageConsoleTest, SaysNothingOfPrivateOnes) {
  Log("a");
  Log("secret", "log", kPrivateTime);
  Log("secret too", "log", kPrivateTime);
  Log("b");
  EXPECT_EQ(Read(), (Strings{"1 a", "2 b"}));
  EXPECT_EQ(console_.Read({}).last, 2u);
  ConsoleQuery by_person;
  by_person.has_private = true;
  EXPECT_EQ(Read(by_person),
            (Strings{"1 a", "2 secret", "3 secret too", "4 b"}));
  EXPECT_EQ(console_.Read(by_person).last, 4u);
}

TEST_F(PageConsoleTest, KeepsTheNewestAndSaysWhatIsMissing) {
  Log("private", "log", kPrivateTime);
  for (size_t i = 0; i < PageConsole::kMostMessages + 5; ++i) {
    Log("m" + std::to_string(i));
  }
  console_.Lose(3);
  const ConsoleAnswer answer = console_.Read({});
  EXPECT_EQ(answer.messages.size(), 100u);
  EXPECT_EQ(answer.messages.back().text, "m1004");
  EXPECT_EQ(answer.left_out, PageConsole::kMostMessages - 100);
  EXPECT_EQ(answer.lost, 8u);
  ConsoleQuery by_person;
  by_person.has_private = true;
  by_person.most = 5000;
  EXPECT_EQ(console_.Read(by_person).messages.front().text, "private");
  MakeContext();
  EXPECT_EQ(console_.Read({}).lost, 0u);
}

TEST_F(PageConsoleTest, CutsALongText) {
  Log(std::string(PageConsole::kMostText + 1, 'x'));
  EXPECT_EQ(console_.Read({}).messages.at(0).text,
            std::string(PageConsole::kMostText, 'x') + "...");
}

TEST_F(PageConsoleTest, StandsStrangeEvents) {
  for (const char* method :
       {"Runtime.consoleAPICalled", "Runtime.exceptionThrown", "Log.entryAdded",
        "Runtime.executionContextCreated", "Page.frameNavigated",
        "Other.thing"}) {
    Hear(method, Json::object());
  }
  EXPECT_LE(Read().size(), 3u);
}

}  // namespace
}  // namespace t1000
