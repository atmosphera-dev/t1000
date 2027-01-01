// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/testing_commands.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "session/blindfold_times.h"
#include "session/page_need.h"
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
    return ActAs(caller, "page.run", parameters);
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
  // The tab gets another document. |type| is how, see PageLoads.
  void Arrive(const std::string& type) {
    const std::string load = "L" + std::to_string(++loads_);
    Say({{"method", "Page.frameStartedNavigating"},
         {"params", {{"loaderId", load}, {"navigationType", type}}}});
    Say({{"method", "Page.frameNavigated"},
         {"params",
          {{"type", "Navigation"},
           {"frame", {{"id", "F"}, {"loaderId", load}}}}}});
  }
  // Nothing from under a blindfold is on its way any more.
  void AnswerAllTools() {
    const std::vector<std::string> asked = page().tools_commands.at(1);
    for (const std::string& command : asked) {
      Say({{"id", Json::parse(command)["id"]}, {"result", Json::object()}});
    }
  }
  // The answers to a script that returns 3.
  void ReturnThree() {
    Answer(Json::object());
    Answer({{"result", {{"value", {{"json", "3"}, {"length", 1}}}}}});
  }
  Json LatestCommand() {
    return Json::parse(page().tools_commands.at(1).back());
  }
  std::string LatestMethod() { return LatestCommand()["method"]; }

  int loads_ = 0;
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
  Blindfold(true);
  EXPECT_EQ(Run("1").code(), "blindfolded");
  Blindfold(false);
  EXPECT_EQ(Run("1").code(), "private-page");
  const CallAnswer by_person = Run("1", kPerson);
  EXPECT_NE(by_person.code(), "private-page");
  // From before the end of the blindfold.
  Arrive("differentDocument");
  EXPECT_EQ(Run("1").code(), "private-page");
  AnswerAllTools();
  // Only a frame of the page.
  Say({{"method", "Page.frameNavigated"},
       {"params", {{"frame", {{"id", "G"}, {"parentId", "F"}}}}}});
  EXPECT_EQ(Run("1").code(), "private-page");
  // It still knows who led to it.
  Arrive("reload");
  EXPECT_EQ(Run("1").code(), "private-page");
  Arrive("differentDocument");
  const CallAnswer answer = Run("1 + 2");
  ReturnThree();
  EXPECT_EQ(answer.value()["value"], 3);
  Arrive("reload");
  EXPECT_NE(Run("1").code(), "private-page");
  // So does one that somebody goes back to.
  Arrive("historyDifferentDocument");
  EXPECT_EQ(Run("1").code(), "private-page");
}

TEST_F(TestingCommandsTest, AnAgentReloadsAPrivatePageWithoutItsReferrer) {
  page().events()->OnNavigationState(1, {"http://a/#top", false, false, false});
  SessionCommandTest::Run();
  Blindfold(true, kPerson);
  Blindfold(false, kPerson);
  AnswerAllTools();
  DescribeAgain();
  const auto latest = [this] { return page().calls.back(); };
  ActAs(kPerson, "tab.reload", {{"tab", tab_}});
  EXPECT_EQ(latest(), "reload");
  Engine().OnNavigationComplete(1, ++request_, ++document_, 200);
  SessionCommandTest::Run();

  const CallAnswer answer = Ask("tab.reload", {{"tab", tab_}});
  EXPECT_EQ(latest(), "go http://a/");
  Arrive("differentDocument");
  Engine().OnNavigationState(1, {"http://a/", false, false, false});
  Engine().OnNavigationComplete(1, ++request_, ++document_, 200);
  SessionCommandTest::Run();
  Pass(std::chrono::milliseconds(300));  // For the state of the browser.
  // The rest of the address gets there without another load. Then it is
  // reloaded as such.
  EXPECT_EQ(LatestCommand()["params"]["expression"],
            "if (location.href === \"http://a/\") location.replace(\"#top\")");
  Answer(Json::object());
  EXPECT_EQ(latest(), "reload");
  EXPECT_EQ(answer.code(), "none");
  Engine().OnNavigationComplete(1, ++request_, ++document_, 200);
  SessionCommandTest::Run();
  Pass(std::chrono::seconds(2));
  EXPECT_EQ(answer.value()["status"], 200);

  Ask("tab.reload", {{"tab", tab_}});
  EXPECT_EQ(latest(), "reload") << "it is not private any more";
}

// The second step of a reload is for the page of the first one.
TEST_F(TestingCommandsTest, AReloadLeavesAloneWhatSomebodyElseHasOpened) {
  const auto latest = [this] { return page().calls.back(); };
  const auto load = [this](const std::string& url) {
    Engine().OnNavigationState(1, {url, false, false, false});
    Engine().OnNavigationComplete(1, ++request_, ++document_, 200);
    SessionCommandTest::Run();
    Pass(std::chrono::milliseconds(300));
  };
  for (const bool has_arrived : {false, true}) {
    Engine().OnNavigationState(1, {"http://a/#top", false, false, false});
    SessionCommandTest::Run();
    Blindfold(true, kPerson);
    Blindfold(false, kPerson);
    AnswerAllTools();
    DescribeAgain();
    const CallAnswer answer = Ask("tab.reload", {{"tab", tab_}});
    EXPECT_EQ(latest(), "go http://a/");
    load("http://a/");
    const std::string script = LatestCommand()["params"]["expression"];
    EXPECT_NE(script.find("location.replace(\"#top\")"), std::string::npos);
    EXPECT_NE(script.find("\"http://a/\""), std::string::npos)
        << "only there: " << script;
    ActAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
    if (has_arrived) {
      load("http://b/");
    }
    const std::vector<std::string> asked = page().tools_commands.at(1);
    for (const std::string& command : asked) {
      if (command.find("location.replace") != std::string::npos) {
        Say({{"id", Json::parse(command)["id"]}, {"result", Json::object()}});
      }
    }
    Pass(std::chrono::seconds(2));
    EXPECT_EQ(latest(), "go http://b/");
    EXPECT_NE(answer.code(), "none");
    if (!has_arrived) {
      load("http://b/");
    }
  }
}

// The tab is the person's by then. |step| is how far the reload has come.
TEST_F(TestingCommandsTest, AReloadDoesNotGoOnUnderAPerson) {
  for (const int step : {1, 2}) {
    SCOPED_TRACE(step);
    Engine().OnNavigationState(1, {"http://a/#top", false, false, false});
    SessionCommandTest::Run();
    Blindfold(true, kPerson);
    Blindfold(false, kPerson);
    AnswerAllTools();
    DescribeAgain();
    const CallAnswer answer = Ask("tab.reload", {{"tab", tab_}});
    EXPECT_EQ(page().calls.back(), "go http://a/");
    const auto take_over = [this] {
      Ask("help.ask",
          {{"session", session_}, {"reason", "Look."}, {"seconds", 0}});
      CallAs(kPerson, "control.take", {{"session", session_}});
    };
    if (step == 1) {
      take_over();
    }
    const size_t before = page().tools_commands.at(1).size();
    Engine().OnNavigationState(1, {"http://a/", false, false, false});
    Engine().OnNavigationComplete(1, ++request_, ++document_, 200);
    SessionCommandTest::Run();
    Pass(std::chrono::milliseconds(300));
    if (step == 2) {
      take_over();
    }
    const auto asked = page().tools_commands.at(1);
    const bool has_begun = std::any_of(
        asked.begin() + static_cast<long>(before), asked.end(),
        [](const std::string& command) {
          return command.find("location.replace") != std::string::npos;
        });
    EXPECT_EQ(has_begun, step == 2);
    AnswerAllTools();
    Pass(std::chrono::seconds(2));
    EXPECT_EQ(page().calls.back(), "go http://a/") << "and no reload";
    EXPECT_NE(answer.code(), "none");
    EXPECT_EQ(answer.code(), Ask("tab.reload", {{"tab", tab_}}).code());
    CallAs(kPerson, "control.give", {{"session", session_}});
  }
}

// A script belongs to the time in which it was accepted.
TEST_F(TestingCommandsTest, EndsTheCallOfAScriptWhenABlindfoldBegins) {
  const CallAnswer answer = Run("await later()");
  Answer(Json::object());
  const Json running = LatestCommand();
  EXPECT_NE(ToText(running).find("await later()"), std::string::npos);
  EXPECT_EQ(answer.code(), "none");
  Blindfold(true, kPerson);
  EXPECT_EQ(answer.code(), "blindfolded");
  EXPECT_NE(answer.error().message.find("may still be running"),
            std::string::npos);
  Say({{"id", running["id"]},
       {"result",
        {{"result", {{"value", {{"json", "\"secret\""}, {"length", 8}}}}}}}});
  EXPECT_EQ(answer.code(), "blindfolded");
}

TEST_F(TestingCommandsTest, ABlindfoldThatIsOverHidesAScriptToo) {
  const CallAnswer answer = Run("await later()");
  Answer(Json::object());
  const Json running = LatestCommand();
  Blindfold(true, kPerson);
  Blindfold(false, kPerson);
  Say({{"id", running["id"]},
       {"result",
        {{"result", {{"value", {{"json", "\"secret\""}, {"length", 8}}}}}}}});
  EXPECT_EQ(answer.code(), "blindfolded");
}

TEST_F(TestingCommandsTest, ABlindfoldLeavesTheScriptsOfPeopleAlone) {
  const CallAnswer answer = Run("1 + 2", kPerson);
  Answer(Json::object());
  const Json running = LatestCommand();
  Blindfold(true, kPerson);
  Say({{"id", running["id"]},
       {"result", {{"result", {{"value", {{"json", "3"}, {"length", 1}}}}}}}});
  EXPECT_EQ(answer.value()["value"], 3);
}

// Also if the caller gets the page at once, which may be from before that.
TEST_F(TestingCommandsTest, SaysIfABusyPageHasNotConfirmedAnInput) {
  Draw(1280, 800);
  for (const bool read : {false, true}) {
    const CallAnswer typed =
        Ask("page.type", {{"tab", tab_}, {"text", "abc"}, {"read", read}});
    AcceptInput();
    if (!read) {
      Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
      Answer({{"executionContextId", 5}});
      Answer({{"result", {{"value", {0, 0, 0, 0, 0, 0}}}}});
      AcceptInput();
    }
    // The second one waits a moment for the first, and then goes out.
    Pass(std::chrono::seconds(2));
    AcceptInput();
    Pass(std::chrono::seconds(5));
    ASSERT_EQ(typed.code(), "") << read;
    EXPECT_NE(typed.value()["note"].get<std::string>().find("busy"),
              std::string::npos)
        << typed.value();
    EXPECT_EQ(typed.value().contains("text"), read);
  }
}

TEST_F(TestingCommandsTest, DoesNotStartAScriptOnceAPersonHelps) {
  Draw(1280, 800);
  Ask("page.type", {{"tab", tab_}, {"text", "abc"}});
  AcceptInput();
  Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
  Answer({{"executionContextId", 5}});
  Answer({{"result", {{"value", {0, 0, 0, 0, 0, 0}}}}});
  AcceptInput();
  ASSERT_NE(ToText(LatestCommand()).find("t1000Input.wait"), std::string::npos);
  const CallAnswer waiting = Run("buy()");
  EXPECT_EQ(waiting.code(), "none");
  Ask("help.ask", {{"session", session_}, {"reason", "Look."}, {"seconds", 0}});
  CallAs(kPerson, "control.take", {{"session", session_}});
  Pass(std::chrono::seconds(5));
  EXPECT_NE(waiting.code(), "none");
  EXPECT_NE(waiting.code(), "");
  EXPECT_EQ(waiting.code(), Run("1").code());
  for (const std::string& command : page().tools_commands.at(1)) {
    EXPECT_EQ(command.find("buy()"), std::string::npos) << command;
  }
}

TEST_F(TestingCommandsTest, DoesNotStartAScriptOnceABlindfoldHasBegun) {
  Draw(1280, 800);
  Ask("page.type", {{"tab", tab_}, {"text", "abc"}});
  AcceptInput();
  Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
  Answer({{"executionContextId", 5}});
  Answer({{"result", {{"value", {0, 0, 0, 0, 0, 0}}}}});
  AcceptInput();
  const Json waiting = LatestCommand();
  ASSERT_NE(ToText(waiting).find("t1000Input.wait"), std::string::npos);
  const CallAnswer answer = Run("steal()");
  EXPECT_EQ(LatestCommand(), waiting) << "it waits for the text";
  Blindfold(true, kPerson);
  EXPECT_EQ(answer.code(), "blindfolded");
  EXPECT_NE(answer.error().message.find("was not run"), std::string::npos);
  Say({{"id", waiting["id"]}, {"result", Json::object()}});
  Pass(std::chrono::seconds(5));
  for (const std::string& command : page().tools_commands.at(1)) {
    EXPECT_EQ(command.find("steal()"), std::string::npos) << command;
  }
}

// Whether the blindfold is over again when the page comes.
class ElementScriptTest : public TestingCommandsTest,
                          public testing::WithParamInterface<bool> {};
INSTANTIATE_TEST_SUITE_P(IsOver, ElementScriptTest, testing::Bool());

// It waits for the page as it is now, because the engine had paused.
TEST_P(ElementScriptTest, DoesNotBeginAfterABlindfoldHasBegun) {
  Ask("page.read", {{"tab", tab_}});
  Pass(PageNeed::kLinger + std::chrono::seconds(1));
  Show(elements_);
  ASSERT_TRUE(page().paused_pages.contains(1));
  const CallAnswer answer = Run("steal()", kAgent, "e1");
  EXPECT_EQ(answer.code(), "none") << "it waits for the page";
  EXPECT_FALSE(page().paused_pages.contains(1));
  Blindfold(true, kPerson);
  EXPECT_EQ(answer.code(), "blindfolded");
  EXPECT_NE(answer.error().message.find("was not run"), std::string::npos);
  if (GetParam()) {
    Blindfold(false, kPerson);
  }
  Pass(std::chrono::milliseconds(1));
  Show(elements_);
  AnswerAllTools();
  DescribeAgain();
  Pass(std::chrono::seconds(5));
  for (const std::string& command : page().tools_commands.at(1)) {
    EXPECT_EQ(command.find("steal()"), std::string::npos) << command;
  }
}

// It waits for what was typed before. That may lead to another page.
TEST_F(TestingCommandsTest, RunsNoScriptInThePageAfterItsOwn) {
  Draw(1280, 800);
  Ask("page.type", {{"tab", tab_}, {"text", "abc"}});
  AcceptInput();
  Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
  Answer({{"executionContextId", 5}});
  Answer({{"result", {{"value", {0, 0, 0, 0, 0, 0}}}}});
  AcceptInput();
  ASSERT_NE(ToText(LatestCommand()).find("t1000Input.wait"), std::string::npos);
  const Json asked = LatestCommand();
  const CallAnswer waiting = Run("buy()");
  EXPECT_EQ(waiting.code(), "none");
  Load("Next");
  Say({{"id", asked["id"]}, {"error", {{"message", "it is gone"}}}});
  EXPECT_EQ(waiting.code(), "page-changed");
  Pass(std::chrono::seconds(5));
  for (const std::string& command : page().tools_commands.at(1)) {
    EXPECT_EQ(command.find("buy()"), std::string::npos) << command;
  }
}

// Without a blindfold just then: the browser brings a page back that has seen
// one.
TEST_F(TestingCommandsTest, EndsAScriptWhenItsPageBecomesPrivate) {
  Blindfold(true, kPerson);
  Blindfold(false, kPerson);
  AnswerAllTools();
  DescribeAgain();
  Arrive("differentDocument");
  const CallAnswer running = Run("await later()");
  Answer(Json::object());
  EXPECT_EQ(running.code(), "none");
  Arrive("historyDifferentDocument");
  EXPECT_EQ(running.code(), "private-page");

  // One that still waits for what was typed before.
  Arrive("differentDocument");
  Draw(1280, 800);
  Ask("page.type", {{"tab", tab_}, {"text", "abc"}});
  AcceptInput();
  Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
  Answer({{"executionContextId", 5}});
  Answer({{"result", {{"value", {0, 0, 0, 0, 0, 0}}}}});
  AcceptInput();
  ASSERT_NE(ToText(LatestCommand()).find("t1000Input.wait"), std::string::npos);
  const CallAnswer waiting = Run("steal()");
  EXPECT_EQ(waiting.code(), "none");
  Arrive("historyDifferentDocument");
  EXPECT_EQ(waiting.code(), "private-page");
  Pass(std::chrono::seconds(5));
  for (const std::string& command : page().tools_commands.at(1)) {
    EXPECT_EQ(command.find("steal()"), std::string::npos) << command;
  }
}

// Its page may have drawn before anybody decided about it.
TEST_F(TestingCommandsTest, KeepsOutOfAPopupThatWaitedUnderABlindfold) {
  Engine().OnPopupOffered(1, 7, "http://a/help");
  SessionCommandTest::Run();
  const Json events =
      Ask("events.read", {{"session", session_}, {"after", 0}}).value();
  const std::string popup = events["list"].back()["popup"];
  Blindfold(true, kPerson);
  Blindfold(false, kPerson);
  AnswerAllTools();
  DescribeAgain();
  Arrive("differentDocument");  // Its opener is not private any more.
  EXPECT_NE(Run("1").code(), "private-page");
  const CallAnswer accepted =
      ActAs(kPerson, "popup.accept", {{"popup", popup}});
  Engine().OnViewReady(2);
  Engine().OnNavigationComplete(2, 0, 9, 200);
  SessionCommandTest::Run();
  CatchUp();
  const Json other = {{"tab", accepted.value()["tab"]}, {"script", "1"}};
  EXPECT_EQ(Ask("page.run", other).code(), "private-page");
}

TEST_F(TestingCommandsTest, KeepsOutOfPagesThatBelongToAPrivateOne) {
  Blindfold(true, kPerson);
  Blindfold(false, kPerson);
  AnswerAllTools();
  DescribeAgain();
  // What comes sooner counts as from under the blindfold.
  std::this_thread::sleep_for(std::chrono::milliseconds(
      static_cast<int>(2 * BlindfoldTimes::kMarginMs)));
  Engine().OnPopupOffered(1, 7, "http://a/help");
  SessionCommandTest::Run();
  const Json events =
      Ask("events.read", {{"session", session_}, {"after", 0}}).value();
  const std::string popup = events["list"].back()["popup"];
  const CallAnswer accepted =
      ActAs(kPerson, "popup.accept", {{"popup", popup}});
  Engine().OnViewReady(2);
  Engine().OnNavigationComplete(2, 0, 9, 200);
  SessionCommandTest::Run();
  const Json other = {{"tab", accepted.value()["tab"]}, {"script", "opener"}};
  EXPECT_EQ(Ask("page.run", other).code(), "private-page");
}

class EmulateCommandTest : public TestingCommandsTest {
 protected:
  void SetUp() override {
    TestingCommandsTest::SetUp();
    answered_ = page().tools_commands.at(1).size();
  }
  // Answers what has been asked since, and refuses |refused|.
  void AnswerAll(const std::string& refused = "", int times = 1000) {
    for (; answered_ < page().tools_commands.at(1).size(); ++answered_) {
      const Json asked = Json::parse(page().tools_commands.at(1)[answered_]);
      Json answer = {{"id", asked["id"]}};
      if (asked["method"] == refused && times-- > 0) {
        answer["error"] = {{"message", "no"}};
      } else {
        answer["result"] = Json::object();
      }
      Say(answer);
    }
  }
  CallAnswer Emulate(Json parameters, const std::string& refused = "") {
    parameters["tab"] = tab_;
    const CallAnswer answer = Ask("tab.emulate", parameters);
    AnswerAll(refused);
    return answer;
  }
  Json Listed() {
    return Ask("session.list")
        .value()["sessions"][0]["tabs"][0]
        .value("emulates", Json());
  }

  size_t answered_ = 0;
};

TEST_F(EmulateCommandTest, ShowsWhatATabPretendsUntilItEnds) {
  EXPECT_TRUE(Listed().is_null());
  const CallAnswer dark =
      Emulate({{"color_scheme", "dark"}, {"language", "de"}});
  EXPECT_EQ(dark.value()["emulates"],
            Json({{"color_scheme", "dark"}, {"language", "de"}}));
  EXPECT_EQ(Listed(), Json({{"color_scheme", "dark"},
                            {"language", "de"},
                            {"by", kAgent.label}}));
  // Each one replaces the one before.
  Emulate({{"touch", true}});
  EXPECT_EQ(Listed(), Json({{"touch", true}, {"by", kAgent.label}}));
  EXPECT_EQ(Emulate(Json::object()).value(),
            Json({{"emulates", Json::object()}}));
  EXPECT_TRUE(Listed().is_null());
}

TEST_F(EmulateCommandTest, KeepsWhatThereWasIfSomethingIsWrong) {
  Emulate({{"touch", true}});
  const CallAnswer wrong =
      Emulate({{"color_scheme", "dark"}}, "Emulation.setEmulatedMedia");
  EXPECT_EQ(wrong.code(), "refused");
  std::string touch;
  for (const std::string& command : page().tools_commands.at(1)) {
    if (command.find("setTouchEmulationEnabled") != std::string::npos) {
      touch = command;
    }
  }
  EXPECT_NE(touch.find("\"enabled\":true"), std::string::npos)
      << "it has put the old one back: " << touch;
  EXPECT_EQ(Emulate({{"language", "german"}}).code(), "bad-parameters");
  EXPECT_EQ(Listed(), Json({{"touch", true}, {"by", kAgent.label}}));
}

TEST_F(EmulateCommandTest, SaysWhyTheBrowserRefuses) {
  const CallAnswer wrong =
      Emulate({{"locale", "nowhere"}}, "Emulation.setLocaleOverride");
  EXPECT_EQ(wrong.code(), "refused");
  EXPECT_NE(wrong.error().message.find("It says: no. "), std::string::npos)
      << wrong.error().message;
  EXPECT_TRUE(Listed().is_null());
  Emulate({{"locale", "de-AT"}, {"timezone", "Europe/Vienna"}});
  EXPECT_EQ(Listed(), Json({{"locale", "de-AT"},
                            {"timezone", "Europe/Vienna"},
                            {"by", kAgent.label}}));
}

// The answers to the first one may come last.
TEST_F(EmulateCommandTest, NamesTheOneWhoWantedItLast) {
  const size_t first = page().tools_commands[1].size();
  Ask("tab.emulate", {{"tab", tab_}, {"color_scheme", "dark"}});
  const size_t second = page().tools_commands[1].size();
  ActAs(kPerson, "tab.emulate",
        {{"tab", tab_}, {"color_scheme", "dark"}, {"touch", true}});
  const auto asked = page().tools_commands.at(1);
  ASSERT_LT(first, second);
  ASSERT_LT(second, asked.size());
  for (size_t i = second; i < asked.size(); ++i) {
    Say({{"id", Json::parse(asked[i])["id"]}, {"result", Json::object()}});
  }
  for (size_t i = first; i < second; ++i) {
    Say({{"id", Json::parse(asked[i])["id"]}, {"result", Json::object()}});
  }
  EXPECT_EQ(Listed()["by"], kPerson.label);
}

// A failed wish must not come back as what there was before.
TEST_F(EmulateCommandTest, TwoThatFailLeaveNothing) {
  const auto wish = [this](Json parameters) {
    parameters["tab"] = tab_;
    return Ask("tab.emulate", parameters);
  };
  const CallAnswer one = wish({{"touch", true}});
  const CallAnswer two = wish({{"color_scheme", "dark"}});
  AnswerAll("Emulation.setEmulatedMedia", 2);
  EXPECT_EQ(one.code(), "refused");
  EXPECT_EQ(two.code(), "refused");
  EXPECT_TRUE(Listed().is_null());
  std::string last;
  for (const std::string& command : page().tools_commands.at(1)) {
    if (command.find("setTouchEmulationEnabled") != std::string::npos) {
      last = command;
    }
  }
  EXPECT_NE(last.find("\"enabled\":false"), std::string::npos) << last;
}

TEST_F(EmulateCommandTest, NothingComesBackOfAnAgentThatHasLeft) {
  Emulate({{"touch", true}});
  const CallAnswer other =
      CallAs({"another", CallerKind::kAgent}, "tab.emulate",
             {{"tab", tab_}, {"color_scheme", "dark"}});
  LetGoOf(services, kAgent);
  EXPECT_FALSE(Listed().is_null());
  AnswerAll("Emulation.setEmulatedMedia", 1);
  EXPECT_EQ(other.code(), "refused");
  EXPECT_TRUE(Listed().is_null());
}

// The browser may end one thing and then not take it back.
TEST_F(EmulateCommandTest, ShowsWhatIsLeftIfNothingWorks) {
  Emulate({{"touch", true}, {"network", "slow"}});
  Ask("tab.emulate", {{"tab", tab_}, {"color_scheme", "dark"}});
  AnswerAll("Emulation.setEmulatedMedia", 1);  // Touch is off by now.
  EXPECT_EQ(Listed(),
            Json({{"touch", true}, {"network", "slow"}, {"by", kAgent.label}}));
  Ask("tab.emulate", {{"tab", tab_}, {"network", "offline"}});
  const size_t first = answered_;
  Json refused = Json::array();
  for (; answered_ < page().tools_commands.at(1).size(); ++answered_) {
    const Json asked = Json::parse(page().tools_commands.at(1)[answered_]);
    const bool is_touch =
        asked["method"] == "Emulation.setTouchEmulationEnabled";
    const bool is_back = is_touch && asked["params"]["enabled"] == true;
    const bool is_media = asked["method"] == "Emulation.setEmulatedMedia";
    if (is_back || (is_media && refused.empty())) {
      refused.push_back(asked["method"]);
      Say({{"id", asked["id"]}, {"error", {{"message", "no"}}}});
    } else {
      Say({{"id", asked["id"]}, {"result", Json::object()}});
    }
  }
  EXPECT_GT(answered_, first);
  EXPECT_EQ(refused.size(), 2u);
  EXPECT_EQ(Listed(), Json({{"network", "slow"}, {"by", kAgent.label}}));
}

// Somebody has to see that the tab still pretends something.
TEST_F(EmulateCommandTest, ShowsWhatTheBrowserDoesNotEnd) {
  Emulate({{"network", "offline"}});
  EXPECT_EQ(Emulate(Json::object(), "Network.emulateNetworkConditions").code(),
            "refused");
  AnswerAll();
  EXPECT_EQ(Listed()["network"], "offline");
  LetGoOf(services, kAgent);
  AnswerAll("Network.emulateNetworkConditions");
  EXPECT_EQ(Listed()["network"], "offline");
  Emulate(Json::object());
  EXPECT_TRUE(Listed().is_null());
}

TEST_F(EmulateCommandTest, EndsAlsoIfItsAgentLeavesMeanwhile) {
  Ask("tab.emulate", {{"tab", tab_}, {"touch", true}});
  LetGoOf(services, kAgent);
  AnswerAll();
  EXPECT_TRUE(Listed().is_null());
  const Json last = LatestCommand();
  EXPECT_EQ(last["method"], "Network.emulateNetworkConditions");
  size_t on = 0;
  size_t off = 0;
  const auto& commands = page().tools_commands.at(1);
  for (size_t i = 0; i < commands.size(); ++i) {
    if (commands[i].find("setTouchEmulationEnabled") != std::string::npos) {
      (commands[i].find("true") != std::string::npos ? on : off) = i;
    }
  }
  EXPECT_GT(off, on) << "the last word is that there is none";
}

TEST_F(EmulateCommandTest, EndsWithItsAgentAndSurvivesNewTools) {
  Emulate({{"touch", true}});
  const auto times = [this] {
    size_t count = 0;
    for (const std::string& command : page().tools_commands.at(1)) {
      count += command.find("\"maxTouchPoints\"") != std::string::npos ? 1 : 0;
    }
    return count;
  };
  EXPECT_EQ(times(), 1u);
  page().CloseTools(1);
  SessionCommandTest::Run();
  EXPECT_EQ(times(), 2u) << "the new ones know nothing of it";
  LetGoOf(services, {"another"});
  EXPECT_FALSE(Listed().is_null());
  LetGoOf(services, kAgent);
  EXPECT_TRUE(Listed().is_null());
}

class LoginCommandTest : public TestingCommandsTest {
 protected:
  // The server of the page asks, and T1000 finds out who that is.
  CallAnswer Meet(const std::string& realm = "Shop") {
    const CallAnswer answer =
        Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/in"}});
    End(kNavigationNeedsLogin);
    Listen();
    Challenge(realm);
    End(401);
    return answer;
  }
  // The latest load has ended.
  void End(int status) {
    Engine().OnNavigationComplete(1, ++request_, ++document_, status);
    SessionCommandTest::Run();
    Pass(std::chrono::milliseconds(300));
  }
  void Listen(const std::string& url = "http://a/in") {
    const Json tree = LatestOf("Page.getFrameTree");
    const Json enable = LatestOf("Fetch.enable");
    ASSERT_NE(enable["id"], listened_) << "nobody asks who that is";
    listened_ = enable["id"];
    Say({{"id", tree["id"]},
         {"result", {{"frameTree", {{"frame", {{"id", "F"}}}}}}}});
    Say({{"id", enable["id"]}, {"result", Json::object()}});
    EXPECT_EQ(page().calls.back(), "go " + url);
  }
  Json LatestOf(const std::string& method) {
    Json latest = Json::object();
    for (const std::string& command : page().tools_commands.at(1)) {
      const Json asked = Json::parse(command);
      latest = asked["method"] == method ? asked : latest;
    }
    return latest;
  }
  // Whatever the tools have not said yet, they do now.
  void AnswerTools() {
    const auto asked = page().tools_commands.at(1);
    for (const std::string& command : asked) {
      Say({{"id", Json::parse(command)["id"]}, {"result", Json::object()}});
    }
  }
  void Challenge(const std::string& realm,
                 const std::string& origin = "http://a",
                 const std::string& type = "Document") {
    Say({{"method", "Fetch.authRequired"},
         {"params",
          {{"requestId", "R" + std::to_string(++challenges_)},
           {"resourceType", type},
           {"frameId", "F"},
           {"authChallenge",
            {{"origin", origin}, {"realm", realm}, {"source", "Server"}}}}}});
    // The browser has taken what it was told.
    ASSERT_EQ(LatestMethod(), "Fetch.continueWithAuth");
    Answer(Json::object());
  }
  CallAnswer LogIn(const Json& login, const Caller& caller = kPerson) {
    return ActAs(caller, "login.answer",
                 {{"tab", tab_},
                  {"login", login},
                  {"user", "ann"},
                  {"password", "hunter2"}});
  }
  bool HasSent(const std::string& text) {
    const auto& asked = page().tools_commands.at(1);
    return std::any_of(asked.begin(), asked.end(), [&](const auto& command) {
      return command.find(text) != std::string::npos;
    });
  }
  std::string Journal() {
    return ToText(
        Ask("events.read", {{"session", session_}, {"after", 0}}).value());
  }

  int challenges_ = 0;
  Json listened_;  // The latest "Fetch.enable" that Listen() has answered.
};

TEST_F(LoginCommandTest, SaysWhoWantsALogin) {
  const CallAnswer met = Meet();
  EXPECT_EQ(met.code(), "login-needed");
  const Json details = met.error().details;
  EXPECT_EQ(details["origin"], "http://a");
  EXPECT_EQ(details["realm"], "Shop");
  EXPECT_FALSE(met.value().contains("events")) << "the error says it all";
  const Json shown =
      Ask("session.list").value()["sessions"][0]["tabs"][0]["login"];
  EXPECT_EQ(shown, Json({{"login", details["login"]},
                         {"origin", "http://a"},
                         {"realm", "Shop"},
                         {"unencrypted", true}}));
  EXPECT_NE(Journal().find("login.needed"), std::string::npos);
  EXPECT_EQ(Journal().find("login.ended"), std::string::npos);
  // A blindfold may have changed what there is.
  Blindfold(true, kPerson);
  Blindfold(false, kPerson);
  EXPECT_EQ(LogIn(details["login"]).code(), "no-login");
  EXPECT_TRUE(std::any_of(
      people_heard_.begin(), people_heard_.end(), [](const Event& event) {
        return ToText(event.data).find("login.ended") != std::string::npos ||
               event.name == "login.ended";
      }));
}

// They would be in events for everybody, and in recordings.
TEST_F(LoginCommandTest, TellsNobodyAPassword) {
  const Json login = Meet().error().details["login"];
  emitted_.clear();
  people_heard_.clear();
  const CallAnswer answer = LogIn(login);
  Listen();
  EXPECT_EQ(LogIn(login).code(), "login-running");
  Challenge("Shop");
  EXPECT_TRUE(HasSent("hunter2"));
  End(200);
  Pass(std::chrono::seconds(2));
  EXPECT_EQ(answer.code(), "");
  bool heard = false;
  for (const auto* const events : {&emitted_, &people_heard_}) {
    for (const auto& event : *events) {
      const std::string text = ToText(event.data);
      EXPECT_EQ(text.find("hunter2"), std::string::npos) << text;
      EXPECT_EQ(text.find("\"ann\""), std::string::npos) << text;
      heard |= text.find("login.answer") != std::string::npos;
    }
  }
  EXPECT_TRUE(heard);
  EXPECT_NE(Journal().find("input.login"), std::string::npos);
  EXPECT_EQ(Journal().find("hunter2"), std::string::npos);
}

TEST_F(LoginCommandTest, GivesItOnlyToWhomTheCallerHasSeen) {
  const Json first = Meet().error().details["login"];
  const Json second = Meet("Office").error().details["login"];
  EXPECT_NE(first, second);
  const CallAnswer late = LogIn(first);
  EXPECT_EQ(late.code(), "login-changed");
  EXPECT_EQ(late.error().details["login"], second);
  EXPECT_EQ(late.error().details["realm"], "Office");
  // The server asks for something else when it is about to get it.
  const CallAnswer other = LogIn(second);
  Listen();
  Challenge("Cellar");
  End(401);
  Pass(std::chrono::seconds(2));
  EXPECT_EQ(other.code(), "login-changed");
  EXPECT_EQ(other.error().details["realm"], "Cellar");
  EXPECT_FALSE(HasSent("hunter2"));
  EXPECT_EQ(Journal().find("input.login"), std::string::npos);
}

TEST_F(LoginCommandTest, SaysIfItIsNotKnownWhetherItWasRight) {
  const CallAnswer unsent = LogIn(Meet().error().details["login"]);
  Listen();
  ActAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  Engine().OnNavigationComplete(1, ++request_, 0, kNavigationAborted);
  SessionCommandTest::Run();
  EXPECT_EQ(unsent.code(), "login-interrupted");
  EXPECT_EQ(unsent.error().details["sent"], false);
  End(200);
  EXPECT_EQ(Journal().find("input.login"), std::string::npos);

  const CallAnswer sent = LogIn(Meet().error().details["login"]);
  Listen();
  Challenge("Shop");
  Engine().OnNavigationComplete(1, ++request_, 0, kNavigationAborted);
  SessionCommandTest::Run();
  EXPECT_EQ(sent.code(), "login-interrupted");
  EXPECT_EQ(sent.error().details["sent"], true);
  EXPECT_EQ(Journal().find("input.login"), std::string::npos);
}

TEST_F(LoginCommandTest, ANewerNavigationEndsItBeforeTheToolsAreReady) {
  const CallAnswer late = LogIn(Meet().error().details["login"]);
  const size_t before = page().calls.size();
  const CallAnswer other =
      ActAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  EXPECT_EQ(late.code(), "login-interrupted");
  EXPECT_EQ(late.error().details["sent"], false);
  AnswerTools();
  ASSERT_EQ(page().calls.size(), before + 1);
  EXPECT_EQ(page().calls.back(), "go http://b/");
  End(kNavigationNeedsLogin);
  EXPECT_EQ(LatestMethod(), "Fetch.enable") << "it has a discovery of its own";
  Listen("http://b/");
  Challenge("Office", "http://b");
  End(401);
  EXPECT_EQ(other.code(), "login-needed");
  EXPECT_EQ(other.error().details["origin"], "http://b");
  EXPECT_FALSE(HasSent("hunter2"));
}

// An address that has failed before is not the one that asks now.
TEST_F(LoginCommandTest, FindsWhoAsksBehindAMoveInTheHistory) {
  for (const char* move : {"tab.back", "tab.forward", "tab.reload"}) {
    Engine().OnNavigationState(1, {"http://a/x", true, true, false});
    Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/old"}});
    End(-105);
    const CallAnswer moved = Ask(move, {{"tab", tab_}});
    End(kNavigationNeedsLogin);
    Engine().OnNavigationState(1, {"http://b/in", true, true, false});
    SessionCommandTest::Run();
    Listen("http://b/in");
    Challenge("Shop", "http://b");
    End(401);
    EXPECT_EQ(moved.code(), "login-needed") << move;
    EXPECT_EQ(moved.error().details["origin"], "http://b") << move;
  }
}

// The tab is the person's by then, and the login may be theirs to give.
TEST_F(LoginCommandTest, AnAgentsLoginDoesNotGoOnUnderAPerson) {
  const Json login = Meet().error().details["login"];
  const CallAnswer late = LogIn(login, kAgent);
  Ask("help.ask",
      {{"session", session_}, {"reason", "Log in."}, {"seconds", 0}});
  CallAs(kPerson, "control.take", {{"session", session_}});
  const size_t before = page().calls.size();
  AnswerTools();
  EXPECT_EQ(page().calls.size(), before) << page().calls.back();
  const CallAnswer other =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  EXPECT_NE(other.code(), "");
  EXPECT_NE(other.code(), "none");
  EXPECT_EQ(late.code(), other.code());
  EXPECT_FALSE(HasSent("hunter2"));
  const CallAnswer theirs = LogIn(login);
  Listen();
  Challenge("Shop");
  End(200);
  Pass(std::chrono::seconds(2));
  EXPECT_EQ(theirs.code(), "") << "it still waits for an answer";
}

// The page loads already, but its server has not asked yet.
TEST_F(LoginCommandTest, AnAgentsLoginIsNotGivenOnceAPersonHelps) {
  const Json login = Meet().error().details["login"];
  const CallAnswer late = LogIn(login, kAgent);
  Listen();
  Ask("help.ask",
      {{"session", session_}, {"reason", "Log in."}, {"seconds", 0}});
  CallAs(kPerson, "control.take", {{"session", session_}});
  Challenge("Shop");
  End(401);
  Pass(std::chrono::seconds(2));
  EXPECT_FALSE(HasSent("hunter2"));
  EXPECT_NE(late.code(), "");
  EXPECT_NE(late.code(), "none");
  EXPECT_NE(late.code(), "wrong-login");
  const CallAnswer theirs = LogIn(login);
  Listen();
  Challenge("Shop");
  End(200);
  Pass(std::chrono::seconds(2));
  EXPECT_EQ(theirs.code(), "") << "it still waits for an answer";
}

TEST_F(LoginCommandTest, DoesNotWaitForToolsThatNeverAnswer) {
  const CallAnswer late = LogIn(Meet().error().details["login"]);
  const size_t asked = page().calls.size();
  Pass(std::chrono::seconds(10));
  ASSERT_EQ(page().calls.size(), asked + 1) << "it loads all the same";
  EXPECT_EQ(page().calls.back(), "go http://a/in");
  End(kNavigationNeedsLogin);
  Pass(std::chrono::seconds(2));
  EXPECT_NE(late.code(), "");
  EXPECT_NE(late.code(), "none");
  const size_t before = page().calls.size();
  AnswerTools();
  EXPECT_EQ(page().calls.size(), before) << "too late";
}

// The load had ended already when somebody stopped it.
TEST_F(LoginCommandTest, NobodyLooksForWhoAsksOnceItIsStopped) {
  const CallAnswer met =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/in"}});
  Ask("tab.stop", {{"tab", tab_}});
  const size_t before = page().calls.size();
  End(kNavigationNeedsLogin);
  AnswerTools();
  Pass(std::chrono::seconds(10));
  EXPECT_EQ(page().calls.size(), before) << page().calls.back();
  EXPECT_EQ(met.code(), "login-needed");
  EXPECT_FALSE(met.error().details.contains("login"));
}

// Each load has a login of its own, whoever has gone where since.
TEST_F(LoginCommandTest, TellsNobodyOfTheLoginBehindAnotherLoad) {
  const CallAnswer first =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/in"}});
  End(kNavigationNeedsLogin);
  Listen();
  const CallAnswer second =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://b/in"}});
  Engine().OnNavigationComplete(1, ++request_, 0, kNavigationAborted);
  SessionCommandTest::Run();
  End(kNavigationNeedsLogin);
  Listen("http://b/in");
  Challenge("Office", "http://b");
  End(401);
  Pass(std::chrono::seconds(10));
  EXPECT_EQ(first.code(), "login-needed");
  EXPECT_FALSE(first.error().details.contains("login"))
      << first.error().details;
  EXPECT_EQ(second.error().details["origin"], "http://b");
}

TEST_F(LoginCommandTest, StoppingEndsALoginThatHasNotBegun) {
  const Json login = Meet().error().details["login"];
  const CallAnswer late = LogIn(login);
  const size_t before = page().calls.size();
  const CallAnswer stopped = ActAs(kPerson, "tab.stop", {{"tab", tab_}});
  EXPECT_EQ(stopped.value()["was_loading"], true);
  EXPECT_EQ(late.code(), "login-interrupted");
  AnswerTools();
  for (size_t i = before; i < page().calls.size(); ++i) {
    EXPECT_FALSE(page().calls[i].starts_with("go ")) << page().calls[i];
  }
  EXPECT_FALSE(HasSent("hunter2"));
}

TEST_F(LoginCommandTest, KeepsTheLoginIfTheBrowserTakesNoAddress) {
  const Json login = Meet().error().details["login"];
  page().accepts_urls = false;
  EXPECT_NE(
      ActAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://b/"}}).code(),
      "");
  page().accepts_urls = true;
  const CallAnswer answer = LogIn(login);
  Listen();
  Challenge("Shop");
  End(200);
  Pass(std::chrono::seconds(2));
  EXPECT_EQ(answer.code(), "");
}

// Else its address would be told as if somebody had asked for it just now.
TEST_F(LoginCommandTest, AFindingThatHasNotBegunEndsWithTheBlindfold) {
  Blindfold(true, kPerson);
  ActAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://a/private"}});
  End(kNavigationNeedsLogin);
  emitted_.clear();
  Blindfold(false, kPerson);
  const size_t before = page().calls.size();
  AnswerTools();
  for (size_t i = before; i < page().calls.size(); ++i) {
    EXPECT_NE(page().calls[i], "go http://a/private");
  }
  EXPECT_EQ(ToText(Ask("session.list").value()).find("a/private"),
            std::string::npos);
  for (const Event& event : emitted_) {
    EXPECT_EQ(ToText(event.data).find("a/private"), std::string::npos)
        << event.name;
  }
}

// The same if the load itself ends only after that.
TEST_F(LoginCommandTest, ALoadFromUnderABlindfoldIsNotRepeatedAfterIt) {
  Blindfold(true, kPerson);
  ActAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://a/private"}});
  Blindfold(false, kPerson);
  emitted_.clear();
  const size_t before = page().calls.size();
  End(kNavigationNeedsLogin);
  AnswerTools();
  Pass(std::chrono::seconds(10));
  for (size_t i = before; i < page().calls.size(); ++i) {
    EXPECT_NE(page().calls[i], "go http://a/private");
  }
  EXPECT_EQ(ToText(Ask("session.list").value()).find("a/private"),
            std::string::npos);
  for (const Event& event : emitted_) {
    EXPECT_EQ(ToText(event.data).find("a/private"), std::string::npos)
        << event.name;
  }
}

// What counts is when somebody has asked for the load, and not since when the
// tab is at that address.
TEST_F(LoginCommandTest, FindsWhoAsksWhenAPersonReloadsAfterABlindfold) {
  Blindfold(true, kPerson);
  Engine().OnNavigationState(1, {"http://a/in", false, false, false});
  SessionCommandTest::Run();
  describes_again_ = false;
  Blindfold(false, kPerson);
  const CallAnswer met = ActAs(kPerson, "tab.reload", {{"tab", tab_}});
  End(kNavigationNeedsLogin);
  Engine().OnNavigationState(1, {"http://a/in", false, false, false});
  SessionCommandTest::Run();
  Listen("http://a/in");
  Challenge("Shop");
  End(401);
  Pass(std::chrono::seconds(2));
  EXPECT_EQ(met.code(), "login-needed");
  EXPECT_EQ(met.error().details["realm"], "Shop");
}

// The page that wants the next one comes before all is told of the first.
TEST_F(LoginCommandTest, FindsTheNextOneBehindTheFirst) {
  const CallAnswer first = LogIn(Meet().error().details["login"]);
  Listen();
  Challenge("Shop");
  Engine().OnNavigationComplete(1, ++request_, ++document_, 200);
  Engine().OnNavigationComplete(1, 0, ++document_, kNavigationNeedsLogin);
  SessionCommandTest::Run();
  Engine().OnNavigationState(1, {"http://c/", false, false, false});
  Pass(std::chrono::seconds(2));
  EXPECT_EQ(first.code(), "") << "it has got its page";
  EXPECT_NE(Journal().find("input.login"), std::string::npos);
  Listen("http://c/");
  Challenge("Cellar", "http://c");
  End(401);
  Pass(std::chrono::seconds(2));
  EXPECT_EQ(
      Ask("session.list").value()["sessions"][0]["tabs"][0]["login"]["origin"],
      "http://c");
}

// Only a picture has got it, and nobody knows whether that is right.
TEST_F(LoginCommandTest, SaysNothingOfALoginThatThePageDidNotNeed) {
  const CallAnswer answer = LogIn(Meet().error().details["login"]);
  Listen();
  Challenge("Shop", "http://a", "Image");
  End(200);
  Pass(std::chrono::seconds(2));
  EXPECT_EQ(answer.code(), "");
  EXPECT_TRUE(HasSent("hunter2"));
  EXPECT_EQ(Journal().find("input.login"), std::string::npos);
}

TEST_F(LoginCommandTest, SaysIfOthersCanReadIt) {
  const CallAnswer met = Meet();
  EXPECT_EQ(met.error().details["unencrypted"], true);
  EXPECT_NE(met.error().message.find("not encrypted"), std::string::npos);
}

TEST_F(TestingCommandsTest, HidesWhatItReadsIfThePageBecomesPrivate) {
  Ask("page.read", {{"tab", tab_}});
  const CallAnswer element =
      Ask("element.read", {{"tab", tab_}, {"ref", "e1"}});
  const CallAnswer measures = Ask("page.measure", {{"tab", tab_}});
  EXPECT_EQ(element.code(), "none");
  EXPECT_EQ(measures.code(), "none");
  Blindfold(true, kPerson);
  Blindfold(false, kPerson);
  Pass(std::chrono::seconds(10));
  for (const CallAnswer& answer : {element, measures}) {
    EXPECT_NE(answer.code(), "none");
    EXPECT_NE(answer.code(), "");
    EXPECT_NE(answer.code(), "no-answer");
  }
}

// What was measured in between is from the private one.
TEST_F(TestingCommandsTest, HidesWhatItReadsIfThePageWasPrivateMeanwhile) {
  Blindfold(true, kPerson);
  Blindfold(false, kPerson);
  AnswerAllTools();
  DescribeAgain();
  Arrive("differentDocument");
  Ask("page.read", {{"tab", tab_}});
  const CallAnswer element =
      Ask("element.read", {{"tab", tab_}, {"ref", "e1"}});
  const CallAnswer measures = Ask("page.measure", {{"tab", tab_}});
  EXPECT_EQ(element.code(), "none");
  EXPECT_EQ(measures.code(), "none");
  Arrive("historyDifferentDocument");
  Arrive("differentDocument");
  EXPECT_NE(Run("1").code(), "private-page") << "it is public again";
  Pass(std::chrono::seconds(10));
  EXPECT_EQ(element.code(), "private-page");
  EXPECT_EQ(measures.code(), "private-page");
}

TEST_F(TestingCommandsTest, WhoeverLooksIntoAPageHearsThatItCloses) {
  Ask("page.read", {{"tab", tab_}});
  const CallAnswer element =
      Ask("element.read", {{"tab", tab_}, {"ref", "e1"}});
  const CallAnswer measures = Ask("page.measure", {{"tab", tab_}});
  EXPECT_EQ(element.code(), "none");
  EXPECT_EQ(measures.code(), "none");
  Ask("tab.close", {{"tab", tab_}});
  EXPECT_EQ(element.code(), "closed");
  EXPECT_EQ(measures.code(), "closed");
}

TEST_F(TestingCommandsTest, MeasuresAPage) {
  const CallAnswer answer = Ask("page.measure", {{"tab", tab_}});
  Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
  Answer({{"executionContextId", 7}});
  EXPECT_EQ(LatestMethod(), "Runtime.evaluate");
  EXPECT_EQ(LatestCommand()["params"]["contextId"], 7);
  Answer({{"result",
           {{"value",
             {{"firstByte", 12.4},
              {"loaded", 0},
              {"largest", {{"at", 80}, {"element", "img.big"}, {"url", ""}}},
              {"elements", 9}}}}}});
  EXPECT_EQ(LatestMethod(), "Performance.enable");
  Answer(Json::object());
  EXPECT_EQ(LatestMethod(), "Performance.getMetrics");
  Answer({{"metrics", {{{"name", "JSHeapUsedSize"}, {"value", 1000}}}}});
  const Json value = answer.value();
  EXPECT_EQ(value["times"], Json({{"first_byte", 12}, {"largest_paint", 80}}));
  EXPECT_EQ(value["largest"], Json({{"element", "img.big"}}));
  EXPECT_EQ(value["memory"], Json({{"elements", 9}, {"script_memory", 1000}}));
  EXPECT_EQ(value["shifts"]["score"], 0);
  EXPECT_TRUE(value.contains("note")) << "it has not loaded yet";

  const CallAnswer busy = Ask("page.measure", {{"tab", tab_}});
  Pass(std::chrono::seconds(10));
  EXPECT_EQ(busy.code(), "no-answer");
  Blindfold(true, kPerson);
  Blindfold(false, kPerson);
  EXPECT_EQ(Ask("page.measure", {{"tab", tab_}}).code(), "private-page");
}

TEST_F(TestingCommandsTest, ReadsAnElement) {
  Ask("page.read", {{"tab", tab_}});
  const CallAnswer answer = Ask("element.read", {{"tab", tab_}, {"ref", "e1"}});
  Answer({{"result", {{"objectId", "D"}}}});
  Answer({{"node", {{"backendNodeId", 1}}}});
  EXPECT_EQ(LatestMethod(), "DOM.resolveNode");
  EXPECT_EQ(LatestCommand()["params"]["backendNodeId"], 2);
  EXPECT_EQ(answer.code(), "none");
  Pass(std::chrono::seconds(10));
  EXPECT_EQ(answer.code(), "no-answer");
  EXPECT_EQ(Ask("element.read", {{"tab", tab_}, {"ref", "e9"}}).code(),
            "unknown-reference");
  Blindfold(true, kPerson);
  Blindfold(false, kPerson);
  EXPECT_EQ(Ask("element.read", {{"tab", tab_}, {"ref", "e1"}}).code(),
            "private-page");
}

TEST(DescribeElementTest, TellsWhatIsKnown) {
  ReadElementResult result;
  result.element.html = "<p>ä</p>";
  result.element.characters = 8;
  EXPECT_EQ(DescribeElement(result).value,
            Json({{"html", "<p>ä</p>"},
                  {"styles", Json::object()},
                  {"note", "It takes no place on the page."}}));
  result.element.characters = 9;
  result.element.box = ElementBox{1, 2, 3, 4, {5, 6, 7, 8}, {}, {}};
  result.element.styles = {{"color", "red", "p", "http://a/x.css:3", true},
                           {"top", "auto", "", "", false}};
  EXPECT_EQ(DescribeElement(result).value, Json::parse(R"js({
      "html": "<p>ä</p>", "cut": true, "characters": 9,
      "box": {"x": 1.0, "y": 2.0, "width": 3.0, "height": 4.0,
              "margin": {"top": 5.0, "right": 6.0, "bottom": 7.0,
                         "left": 8.0}},
      "styles": {"color": {"value": "red", "rule": "p",
                           "at": "http://a/x.css:3", "inherited": true},
                 "top": {"value": "auto"}}})js"));
  const auto code = [&result](ElementInTools::State state) {
    result.element.state = state;
    return DescribeElement(result).error->code;
  };
  EXPECT_EQ(code(ElementInTools::State::kGone), "stale-reference");
  EXPECT_EQ(code(ElementInTools::State::kOutOfReach), "out-of-reach");
  EXPECT_EQ(code(ElementInTools::State::kEnded), "closed");
}

class ConsoleCommandTest : public TestingCommandsTest {
 protected:
  static double NowMs() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
  }
  void Log(const std::string& text) {
    Say({{"method", "Runtime.consoleAPICalled"},
         {"params",
          {{"type", "log"},
           {"timestamp", NowMs() + shift_},
           {"args", {{{"type", "string"}, {"value", text}}}}}}});
  }
  // Answers all commands to the developer tools that have no answer yet.
  void AnswerAll() {
    for (; answered_ < page().tools_commands.at(1).size(); ++answered_) {
      const Json asked = Json::parse(page().tools_commands.at(1)[answered_]);
      Say({{"id", asked["id"]},
           {"result", {{"frameTree", {{"frame", {{"id", "F"}}}}}}}});
    }
  }
  std::string Texts(const CallAnswer& answer) {
    std::string texts;
    for (const Json& message : answer.value()["messages"]) {
      texts += message["text"].get<std::string>() + " ";
    }
    return texts;
  }
  CallAnswer Read(const Caller& caller = kAgent) {
    const CallAnswer answer = CallAs(caller, "console.read", {{"tab", tab_}});
    AnswerAll();
    return answer;
  }
  size_t TimesAsked(const std::string& method) {
    size_t count = 0;
    for (const std::string& command : page().tools_commands.at(1)) {
      count += Json::parse(command)["method"] == method ? 1 : 0;
    }
    return count;
  }

  size_t answered_ = 0;
  double shift_ = 0;  // Of the time of the messages.
};

TEST_F(ConsoleCommandTest, ListensFromTheFirstCallOn) {
  EXPECT_EQ(TimesAsked("Runtime.enable"), 0u);
  const CallAnswer first = CallAs(kAgent, "console.read", {{"tab", tab_}});
  const CallAnswer second = CallAs(kAgent, "console.read", {{"tab", tab_}});
  Log("from before");
  EXPECT_EQ(first.code(), "none");
  AnswerAll();
  EXPECT_EQ(Texts(first), "from before ");
  EXPECT_EQ(Texts(second), "from before ");
  Log("later");
  EXPECT_EQ(Texts(Read()), "from before later ");
  EXPECT_EQ(TimesAsked("Runtime.enable"), 1u);
  EXPECT_EQ(TimesAsked("Log.enable"), 1u);
}

TEST_F(ConsoleCommandTest, KeepsPrivateMessagesFromAgents) {
  Read();
  shift_ = -60000;
  Log("before");
  shift_ = 0;
  Blindfold(true, kPerson);
  Log("secret");
  Blindfold(false, kPerson);
  Log("late secret");
  AnswerAll();
  DescribeAgain();
  shift_ = 60000;
  Log("after");
  const CallAnswer told = Read();
  EXPECT_EQ(Texts(told), "before after ");
  EXPECT_EQ(told.value()["last"], 2);
  EXPECT_EQ(Texts(Read(kPerson)), "before secret late secret after ");
}

// The browser would show them as they are now, with what a person has typed.
TEST_F(ConsoleCommandTest, DoesNotLookIntoObjectsFromBeforeABlindfold) {
  Blindfold(true, kPerson);
  Blindfold(false, kPerson);
  AnswerAllTools();
  DescribeAgain();
  const CallAnswer answer = CallAs(kAgent, "console.read", {{"tab", tab_}});
  const auto log_object = [this](const std::string& id) {
    Say({{"method", "Runtime.consoleAPICalled"},
         {"params",
          {{"type", "log"},
           {"timestamp", NowMs() + shift_},
           {"args",
            {{{"type", "string"}, {"value", id}},
             {{"type", "object"},
              {"objectId", id},
              {"description", "Object"}}}}}}});
  };
  shift_ = -60000;
  log_object("before");
  shift_ = 60000;
  log_object("after");
  std::vector<std::string> asked;
  for (; answered_ < page().tools_commands.at(1).size(); ++answered_) {
    const Json command = Json::parse(page().tools_commands.at(1)[answered_]);
    if (command["method"] == "Runtime.callFunctionOn") {
      asked.push_back(command["params"]["objectId"]);
    }
    Say({{"id", command["id"]},
         {"result",
          {{"frameTree", {{"frame", {{"id", "F"}}}}},
           {"result",
            {{"preview",
              {{"type", "object"},
               {"properties",
                {{{"name", "card"},
                  {"type", "string"},
                  {"value", "4711"}}}}}}}}}}});
  }
  EXPECT_EQ(asked, std::vector<std::string>{"after"});
  EXPECT_EQ(Texts(answer), "before object after {card: \"4711\"} ");
}

// While the tools start, what they tell waits. It may be over by then.
TEST_F(ConsoleCommandTest, WhatWaitedSinceABlindfoldStaysPrivate) {
  CallAs(kAgent, "console.read", {{"tab", tab_}});
  Blindfold(true, kPerson);
  shift_ = 60000;  // The clock of the page is wrong.
  Log("secret");
  Blindfold(false, kPerson);
  const auto answer = [this](bool is_last) {
    const std::vector<std::string> commands = page().tools_commands.at(1);
    for (const std::string& command : commands) {
      const Json asked = Json::parse(command);
      if ((asked["method"] == "Log.enable") == is_last) {
        Say({{"id", asked["id"]},
             {"result", {{"frameTree", {{"frame", {{"id", "F"}}}}}}}});
      }
    }
  };
  answer(false);
  DescribeAgain();
  Log("public");
  answer(true);
  answered_ = page().tools_commands.at(1).size() - 1;
  EXPECT_EQ(Texts(Read()), "public ");
  EXPECT_EQ(Texts(Read(kPerson)), "secret public ");
}

TEST_F(ConsoleCommandTest, StopsWhereAPageBreaksTheTools) {
  Read();
  Log("before");
  page().CloseTools(1);
  SessionCommandTest::Run();
  answered_ = page().tools_commands.at(1).size() - 1;  // Those of new tools.
  const CallAnswer stopped = Read();
  EXPECT_EQ(Texts(stopped), "before ");
  EXPECT_TRUE(stopped.value().contains("note"));
  EXPECT_EQ(TimesAsked("Runtime.enable"), 1u);
  Say({{"method", "Page.frameNavigated"},
       {"params", {{"frame", {{"id", "F"}}}}}});
  const CallAnswer next = CallAs(kAgent, "console.read", {{"tab", tab_}});
  Log("next");
  AnswerAll();
  EXPECT_EQ(Texts(next), "next ");
  EXPECT_FALSE(next.value().contains("note"));
  EXPECT_EQ(TimesAsked("Runtime.enable"), 2u);
}

class NetworkCommandTest : public ConsoleCommandTest {
 protected:
  void SetUp() override {
    ConsoleCommandTest::SetUp();
    ListAs(kAgent);
  }

  void Load(const std::string& id, const std::string& method = "GET") {
    Say({{"method", "Network.requestWillBeSent"},
         {"params",
          {{"requestId", id},
           {"type", "Fetch"},
           {"request", {{"url", "http://a/" + id}, {"method", method}}}}}});
    Say({{"method", "Network.responseReceived"},
         {"params", {{"requestId", id}, {"response", {{"status", 200}}}}}});
    Say({{"method", "Network.loadingFinished"},
         {"params", {{"requestId", id}}}});
  }
  CallAnswer ListAs(const Caller& caller) {
    const CallAnswer answer = CallAs(caller, "network.list", {{"tab", tab_}});
    AnswerAll();
    return answer;
  }
  std::string Urls(const CallAnswer& answer) {
    std::string urls;
    for (const Json& request : answer.value()["requests"]) {
      urls += request["url"].get<std::string>().substr(9) + " ";
    }
    return urls;
  }
  // Up to the question for a body.
  CallAnswer Read(const std::string& request, const std::string& part) {
    const CallAnswer answer = Ask(
        "network.read", {{"tab", tab_}, {"request", request}, {"part", part}});
    Say({{"id", Json::parse(page().tools_commands.at(1).back())["id"]},
         {"result", Json::object()}});
    answered_ = page().tools_commands.at(1).size();
    return answer;
  }
};

TEST_F(NetworkCommandTest, DoesNotWaitForABodyForEver) {
  Load("a");
  const CallAnswer late = Read("r1", "received");
  EXPECT_EQ(LatestMethod(), "Network.getResponseBody");
  EXPECT_EQ(late.code(), "none");
  Pass(std::chrono::seconds(10));
  EXPECT_EQ(late.code(), "no-answer");
  const CallAnswer closed = Read("r1", "received");
  Ask("tab.close", {{"tab", tab_}});
  EXPECT_EQ(closed.code(), "closed");
}

TEST_F(NetworkCommandTest, ListsAndReadsRequests) {
  EXPECT_EQ(TimesAsked("Network.enable"), 1u);
  Load("one");
  const CallAnswer list = ListAs(kAgent);
  EXPECT_EQ(Urls(list), "one ");
  EXPECT_TRUE(list.value().contains("note")) << "it began too late";
  const CallAnswer headers = Read("r1", "headers");
  EXPECT_EQ(headers.value()["status"], 200);
  const CallAnswer received = Read("r1", "received");
  EXPECT_EQ(LatestMethod(), "Network.getResponseBody");
  Answer({{"body", "hello"}, {"base64Encoded", false}});
  EXPECT_EQ(received.value()["text"], "hello");
  const CallAnswer sent = Read("r1", "sent");
  EXPECT_EQ(LatestMethod(), "Network.getRequestPostData");
  Answer({{"postData", "a=1"}});
  EXPECT_EQ(sent.value()["text"], "a=1");
  const CallAnswer gone = Read("r1", "received");
  Say({{"id", Json::parse(page().tools_commands.at(1).back())["id"]},
       {"error", {{"message", "No resource"}}}});
  EXPECT_EQ(gone.code(), "no-body");
  EXPECT_EQ(Read("r9", "headers").code(), "unknown-request");
}

TEST_F(NetworkCommandTest, KeepsPrivateRequestsFromAgents) {
  Load("before");
  // What is too close to a blindfold counts as private.
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  Blindfold(true, kPerson);
  Load("secret");
  Blindfold(false, kPerson);
  Load("late-secret");
  AnswerAll();
  DescribeAgain();
  EXPECT_EQ(Urls(ListAs(kPerson)), "before secret late-secret ");
  EXPECT_EQ(Urls(ListAs(kAgent)), "before ");
  EXPECT_EQ(Read("p1", "headers").code(), "unknown-request");
}

// A body is asked for later than its request.
TEST_F(NetworkCommandTest, TellsNothingIfABlindfoldStartsBeforeTheBody) {
  Load("one");
  const CallAnswer received = Read("r1", "received");
  const Json asked = Json::parse(page().tools_commands.at(1).back());
  EXPECT_EQ(asked["method"], "Network.getResponseBody");
  Blindfold(true, kPerson);
  Say({{"id", asked["id"]},
       {"result", {{"body", "secret"}, {"base64Encoded", false}}}});
  EXPECT_EQ(received.code(), "blindfolded");
}

TEST_F(NetworkCommandTest, TellsNothingIfABlindfoldCameAndWentMeanwhile) {
  Load("one");
  const size_t before = page().tools_commands.at(1).size();
  const CallAnswer list = CallAs(kAgent, "network.list", {{"tab", tab_}});
  const CallAnswer said = CallAs(kAgent, "console.read", {{"tab", tab_}});
  const CallAnswer received = Read("r1", "received");
  const Json asked = LatestCommand();
  EXPECT_EQ(asked["method"], "Network.getResponseBody");
  answered_ = before;  // The other two still wait.
  EXPECT_EQ(list.code(), "none");
  Blindfold(true, kPerson);
  Load("secret");
  Blindfold(false, kPerson);
  Say({{"id", asked["id"]},
       {"result", {{"body", "secret"}, {"base64Encoded", false}}}});
  AnswerAll();
  DescribeAgain();
  EXPECT_EQ(received.code(), "blindfolded");
  EXPECT_EQ(list.code(), "blindfolded");
  EXPECT_EQ(said.code(), "blindfolded");
}

TEST(DescribeRequestTest, TellsWhatIsKnown) {
  NetworkRequest request;
  request.handle = "r1";
  request.method = "GET";
  request.url = "http://a/" + std::string(600, 'x');
  request.kind = "fetch";
  ListRequestsResult list;
  list.network.requests = {request};
  list.network.last = 4;
  list.network.is_complete = true;
  Json value = DescribeRequests(list).value;
  EXPECT_EQ(value["requests"][0]["url"].get<std::string>().size(), 503u);
  EXPECT_EQ(value["requests"][0]["pending"], true);
  EXPECT_FALSE(value["requests"][0].contains("status"));
  EXPECT_FALSE(value.contains("note"));
  EXPECT_EQ(value["last"], 4);

  request.is_pending = false;
  request.status = 200;
  request.milliseconds = 12.6;
  request.from_cache = true;
  request.sent = {{"a", "1"}};
  ReadRequestResult read;
  read.request = request;
  value = DescribeRequest(read, RequestPart::kHeaders, 10).value;
  EXPECT_EQ(value["ms"], 13);
  EXPECT_EQ(value["from_cache"], true);
  EXPECT_EQ(value["sent"], Json({{"a", "1"}}));
  EXPECT_EQ(value["url"], request.url);
}

TEST(DescribeRequestTest, SaysThatAnEmptyListIsNotNoRequests) {
  ListRequestsResult list;
  const std::string nothing = DescribeRequests(list).value["note"];
  EXPECT_TRUE(nothing.starts_with(
      "This does not mean that there were no requests: T1000 began to listen"))
      << nothing;
  list.network.requests = {NetworkRequest()};
  const std::string some = DescribeRequests(list).value["note"];
  EXPECT_TRUE(some.starts_with("This is not all: ")) << some;
  list.network.requests.clear();
  list.network.is_complete = true;
  EXPECT_FALSE(DescribeRequests(list).value.contains("note"));
}

TEST(DescribeRequestTest, NamesTheBytesTransferredRatherThanTheBodySize) {
  NetworkRequest request;
  request.bytes = 74;
  ListRequestsResult list;
  list.network.requests = {request};
  const Json listed = DescribeRequests(list).value["requests"][0];
  EXPECT_EQ(listed.value("transferred", 0), 74);
  EXPECT_FALSE(listed.contains("bytes"));
  ReadRequestResult read;
  read.request = request;
  const Json single = DescribeRequest(read, RequestPart::kHeaders, 100).value;
  EXPECT_EQ(single.value("transferred", 0), 74);
  EXPECT_FALSE(single.contains("bytes"));
}

TEST(DescribeRequestTest, CutsABody) {
  ReadRequestResult read;
  read.body = "123456789\u00e4";
  const auto describe = [&](size_t characters) {
    return DescribeRequest(read, RequestPart::kReceivedBody, characters);
  };
  EXPECT_EQ(describe(11).value, Json({{"text", read.body}}));
  EXPECT_EQ(describe(10).value,
            Json({{"text", "123456789"}, {"cut", true}, {"characters", 11}}));
  read.is_base64 = true;
  EXPECT_EQ(describe(11).value, Json({{"base64", read.body}}));
  EXPECT_EQ(describe(10).error->code, "too-large");
  using Problem = ReadRequestResult::Problem;
  read.problem = Problem::kNotComplete;
  EXPECT_EQ(describe(10).error->code, "not-complete");
  read.problem = Problem::kNoBody;
  EXPECT_EQ(describe(10).error->code, "no-body");
}

TEST(DescribeConsoleTest, TellsWhatThereIs) {
  ReadConsoleResult result;
  ConsoleMessage message;
  message.number = 3;
  message.level = ConsoleLevel::kError;
  message.text = "no";
  message.url = "http://a/app.js";
  message.line = 10;
  message.column = 5;
  message.count = 2;
  result.console.messages = {message, {}};
  result.console.last = 7;
  EXPECT_EQ(DescribeConsole(result).value,
            Json::parse(R"({"last": 7, "messages": [
                {"number": 3, "level": "error", "text": "no", "count": 2,
                 "at": "http://a/app.js:10:5"},
                {"number": 0, "level": "info", "text": ""}]})"));
  result.console.messages.clear();
  result.console.left_out = 4;
  result.console.lost = 5;
  result.has_stopped = true;
  const Json value = DescribeConsole(result).value;
  EXPECT_EQ(value["left_out"], 4);
  EXPECT_EQ(value["lost"], 5);
  EXPECT_TRUE(value.contains("note"));
  result.error = PageError::kClosed;
  EXPECT_EQ(DescribeConsole(result).error->code, "closed");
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
