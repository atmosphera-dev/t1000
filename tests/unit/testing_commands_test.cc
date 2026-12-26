// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/testing_commands.h"

#include <gtest/gtest.h>

#include <string>

#include "session_command_test.h"

namespace t1000 {
namespace {

class TestingCommandsTest : public SessionCommandTest {
 protected:
  void SetUp() override {
    OpenTab();
    GoTo("Shop", {Make(2, "button", "Buy")});
    page().refuses_tools = false;
  }

  FakeEngineSession& page() { return *engine->sessions.at(0); }

  CallAnswer Run(const std::string& script,
                 const Caller& caller = kAgent,
                 const std::string& ref = "") {
    Json parameters = {{"tab", tab_}, {"script", script}};
    if (!ref.empty()) {
      parameters["ref"] = ref;
    }
    return CallAs(caller, "page.run", parameters);
  }

  // Answers the latest command to the developer tools.
  void Answer(const Json& result) {
    const Json asked = Json::parse(page().tools_commands.at(1).back());
    Say({{"id", asked["id"]}, {"result", result}});
  }
  void Say(const Json& message) {
    page().tools.at(1).back()->OnToolsMessage(message.dump());
    SessionCommandTest::Run();
  }
  // The answers to a script that returns 3.
  void ReturnThree() {
    Answer(Json::object());
    Answer({{"result", {{"value", {{"json", "3"}, {"length", 1}}}}}});
  }
  std::string LatestMethod() {
    return Json::parse(page().tools_commands.at(1).back())["method"];
  }
};

TEST_F(TestingCommandsTest, RunsAScript) {
  const CallAnswer answer = Run("1 + 2");
  ReturnThree();
  EXPECT_EQ(answer.code(), "");
  EXPECT_EQ(answer.value()["value"], 3);
}

TEST_F(TestingCommandsTest, KnowsTheElementsOfThePage) {
  Ask("page.read", {{"tab", tab_}});
  Run("element.id", kAgent, "e1");
  EXPECT_EQ(LatestMethod(), "Runtime.evaluate");
  Answer({{"result", {{"objectId", "D"}}}});
  Answer({{"node", {{"backendNodeId", 1}}}});
  EXPECT_EQ(LatestMethod(), "DOM.resolveNode");
  EXPECT_EQ(Json::parse(
                page().tools_commands.at(1).back())["params"]["backendNodeId"],
            2);
  EXPECT_EQ(Run("element.id", kAgent, "e9").code(), "unknown-reference");
}

TEST_F(TestingCommandsTest, NeedsAPage) {
  const CallAnswer tab = Ask("tab.open", {{"session", session_}});
  Engine().OnViewReady(2);
  SessionCommandTest::Run();
  EXPECT_EQ(
      Ask("page.run", {{"tab", tab.value()["tab"]}, {"script", "1"}}).code(),
      "no-page");
}

TEST_F(TestingCommandsTest, KeepsOutOfAPageThatHasSeenABlindfold) {
  Blindfold(true, kPerson);
  EXPECT_EQ(Run("1").code(), "blindfolded");
  Blindfold(false, kPerson);
  EXPECT_EQ(Run("1").code(), "private-page");
  const CallAnswer by_person = Run("1", kPerson);
  EXPECT_NE(by_person.code(), "private-page");
  // From before the end of the blindfold.
  const Json gone = {{"method", "Page.frameNavigated"},
                     {"params", {{"frame", {{"id", "F"}}}}}};
  Say(gone);
  EXPECT_EQ(Run("1").code(), "private-page");
  const auto& commands = page().tools_commands.at(1);
  for (const std::string& command : commands) {
    Say({{"id", Json::parse(command)["id"]}, {"result", Json::object()}});
  }
  // Only a frame of the page.
  Say({{"method", "Page.frameNavigated"},
       {"params", {{"frame", {{"id", "G"}, {"parentId", "F"}}}}}});
  EXPECT_EQ(Run("1").code(), "private-page");
  Say(gone);
  const CallAnswer answer = Run("1 + 2");
  ReturnThree();
  EXPECT_EQ(answer.value()["value"], 3);
  // One that the browser had kept.
  Say({{"method", "Page.frameNavigated"},
       {"params",
        {{"frame", {{"id", "F"}}}, {"type", "BackForwardCacheRestore"}}}});
  EXPECT_EQ(Run("1").code(), "private-page");
}

TEST_F(TestingCommandsTest, KeepsOutOfPagesThatBelongToAPrivateOne) {
  Engine().OnPopupOffered(1, 7, "http://a/help");
  SessionCommandTest::Run();
  const Json events =
      Ask("events.read", {{"session", session_}, {"after", 0}}).value();
  const std::string popup = events["list"].back()["popup"];
  Blindfold(true, kPerson);
  Blindfold(false, kPerson);
  const CallAnswer accepted =
      CallAs(kPerson, "popup.accept", {{"popup", popup}});
  Engine().OnViewReady(2);
  Engine().OnNavigationComplete(2, 0, 9, 200);
  SessionCommandTest::Run();
  const Json other = {{"tab", accepted.value()["tab"]}, {"script", "opener"}};
  EXPECT_EQ(Ask("page.run", other).code(), "private-page");
}

ScriptResult With(ScriptResult::Outcome outcome,
                  const std::string& error = "") {
  ScriptResult result;
  result.outcome = outcome;
  result.error = error;
  return result;
}

CommandResult Describe(const ScriptResult& script) {
  RunScriptResult result;
  result.script = script;
  return DescribeRun(result);
}

TEST(DescribeRunTest, TellsWhatWasReturned) {
  ScriptResult script;
  script.value = Json({{"a", 1}});
  EXPECT_EQ(Describe(script).value, Json({{"value", {{"a", 1}}}}));
  const CommandResult nothing = Describe({});
  EXPECT_TRUE(nothing.value["value"].is_null());
  EXPECT_TRUE(nothing.value.contains("note"));
  script = {};
  script.cut = "[1,";
  script.characters = 700;
  const CommandResult cut = Describe(script);
  EXPECT_EQ(cut.value["text"], "[1,");
  EXPECT_EQ(cut.value["cut"], true);
  EXPECT_EQ(cut.value["characters"], 700);
}

TEST(DescribeRunTest, TellsWhatWentWrong) {
  using Outcome = ScriptResult::Outcome;
  ScriptResult thrown = With(Outcome::kThrew, "TypeError: no");
  thrown.line = 2;
  thrown.column = 5;
  thrown.stack = "at script:2:5";
  const CommandResult failed = Describe(thrown);
  EXPECT_EQ(failed.error->code, "script-failed");
  EXPECT_EQ(failed.error->message,
            "TypeError: no (line 2, column 5 of the script)");
  EXPECT_EQ(failed.error->details,
            Json({{"line", 2}, {"column", 5}, {"stack", "at script:2:5"}}));
  const auto code = [](Outcome outcome) {
    return Describe(With(outcome)).error->code;
  };
  EXPECT_EQ(code(Outcome::kNotJson), "not-json");
  EXPECT_EQ(code(Outcome::kTooLong), "timeout");
  EXPECT_EQ(code(Outcome::kStuck), "page-stuck");
  EXPECT_EQ(code(Outcome::kPageGone), "page-changed");
  EXPECT_EQ(code(Outcome::kRefused), "refused");
  EXPECT_EQ(code(Outcome::kNoElement), "stale-reference");
  EXPECT_EQ(code(Outcome::kOutOfReach), "out-of-reach");
  EXPECT_EQ(code(Outcome::kEnded), "closed");
}

}  // namespace
}  // namespace t1000
