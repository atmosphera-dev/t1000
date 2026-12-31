// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/help_commands.h"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <vector>

#include "session_command_test.h"

namespace t1000 {
namespace {

using Names = std::vector<std::string>;

class HelpCommandsTest : public SessionCommandTest {
 protected:
  void SetUp() override { OpenTab(); }

  Json InSession() const { return {{"session", session_}}; }
  CallAnswer AskForHelp() {
    return Ask("help.ask", {{"session", session_}, {"reason", "Log in."}});
  }
};

TEST_F(HelpCommandsTest, APersonHelpsAndTheAgentHearsWhatTheyDid) {
  const CallAnswer asked = AskForHelp();
  EXPECT_EQ(asked.value()["state"], "waiting");
  EXPECT_EQ(asked.value()["reason"], "Log in.");
  const CallAnswer ended =
      Ask("wait", {{"session", session_}, {"until", "help-ended"}});
  EXPECT_FALSE(ended);
  EXPECT_EQ(Ask("help.status", InSession()).value()["state"], "waiting");

  EXPECT_EQ(CallAs(kPerson, "control.take", InSession()).value()["asked_by"],
            "claude");
  const CallAnswer taken = Ask("help.status", InSession());
  EXPECT_EQ(taken.value()["state"], "taken");
  EXPECT_EQ(taken.value()["holder"], "Ann");
  EXPECT_EQ(EventsWith(taken), Names{"control.taken"});
  Happen("input.click");
  EXPECT_FALSE(ended);
  EXPECT_EQ(CallAs(kPerson, "control.give", InSession()).code(), "");
  ASSERT_EQ(ended.code(), "");
  EXPECT_EQ(ended.value()["state"], "given");
  ASSERT_EQ(ended.value()["actions"].size(), 1u);
  EXPECT_EQ(ended.value()["actions"][0]["event"], "input.click");
  // All of it is in the answer already.
  EXPECT_EQ(EventsWith(ended), Names{});
}

TEST_F(HelpCommandsTest, UnderABlindfoldTheAgentHearsOnlyThatItIsOver) {
  Blindfold(true);
  AskForHelp();
  const CallAnswer ended =
      Ask("wait", {{"tab", tab_}, {"until", "help-ended"}});
  CallAs(kPerson, "control.take", InSession());
  Happen("input.text");
  CallAs(kPerson, "control.give", InSession());
  ASSERT_EQ(ended.code(), "");
  EXPECT_EQ(ended.value()["state"], "given");
  EXPECT_FALSE(ended.value().contains("actions"));
  EXPECT_NE(ended.value()["note"].get<std::string>().find("blindfold hides"),
            std::string::npos);
  EXPECT_EQ(services.sharing->HasBlindfold(session_), false);
}

TEST_F(HelpCommandsTest, EventsNameTheRequest) {
  AskForHelp();
  Ask("help.withdraw", InSession());
  EXPECT_EQ(AskForHelp().value()["request"], 2);
  EXPECT_EQ(CallAs(kPerson, "control.take", InSession()).value()["request"], 2);
  const Json listed = CallAs(kPerson, "session.list").value()["sessions"][0];
  EXPECT_EQ(listed["control"]["request"], 2);
  GiveControl();
  TakeControl();  // Nobody has asked for this one.
  std::vector<int> numbers;
  for (const Event& event : emitted_) {
    if (event.name.starts_with("help.") || event.name.starts_with("control.")) {
      numbers.push_back(event.data.value("request", 0));
    }
  }
  EXPECT_EQ(numbers, (std::vector<int>{1, 1, 2, 2, 2, 0}));
}

TEST_F(HelpCommandsTest, APersonTakesControlWhileTheAgentWorks) {
  EXPECT_EQ(
      CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://b/"}}).code(),
      "not-in-control");
  EXPECT_EQ(CallAs(kPerson, "control.take", InSession()).value(),
            Json({{"state", "taken"},
                  {"holder", "Ann"},
                  {"note",
                   "A person has control. Wait with until "
                   "\"help-ended\"."}}));
  const CallAnswer refused =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/"}});
  EXPECT_EQ(refused.code(), "not-in-control");
  EXPECT_TRUE(refused.error().message.starts_with(
      "A person has control. Wait with until \"help-ended\"."));
  EXPECT_EQ(Ask("help.withdraw", InSession()).code(), "not-in-control");
  const CallAnswer ended =
      Ask("wait", {{"session", session_}, {"until", "help-ended"}});
  Happen("input.click");
  EXPECT_FALSE(ended);
  EXPECT_EQ(CallAs(kPerson, "control.give", InSession()).value()["state"],
            "given");
  ASSERT_EQ(ended.code(), "");
  EXPECT_EQ(ended.value()["state"], "given");
  EXPECT_FALSE(ended.value().contains("reason"));
  EXPECT_EQ(ended.value()["actions"][0]["event"], "input.click");
  GoTo("A page");
}

TEST_F(HelpCommandsTest, SaysOnlyWhatGoesForTheBlindfoldThatIsOn) {
  const auto why = [this](const char* command) {
    const bool is_in_tab = command == std::string("page.read");
    return Ask(command, is_in_tab ? Json{{"tab", tab_}} : InSession())
        .error()
        .message;
  };
  const std::string in_control =
      "A person has control, and a blindfold hides the page until they give it "
      "back. Wait with until \"help-ended\".";
  Blindfold(true, kPerson);
  EXPECT_EQ(why("page.read"), in_control);
  EXPECT_EQ(why("blindfold.off"),
            "Only a person can end this blindfold. " + in_control);
  const CallAnswer refused =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/"}});
  EXPECT_EQ(refused.code(), "not-in-control");
  EXPECT_EQ(refused.error().message, in_control);

  LetGoOf(services, kPerson);
  Run();
  EXPECT_EQ(why("page.read"),
            "A person has turned on a blindfold and is gone. Ask for one with "
            "help.ask, then wait with until \"help-ended\".");
  AskForHelp();
  EXPECT_EQ(why("blindfold.off"),
            "Only a person can end this blindfold. A blindfold hides the page, "
            "and a person was asked for help here. Wait with until "
            "\"help-ended\".");
  TakeControl();
  GiveControl();

  Blindfold(true);
  EXPECT_EQ(why("page.read"),
            "An agent has turned on a blindfold, so no agent sees the page. If "
            "nothing private is on it any more, end it with blindfold.off.");
}

TEST_F(HelpCommandsTest, AskingDoesNotSayToReadUnderABlindfold) {
  TakeControl();
  Blindfold(true, kPerson);
  LetGoOf(services, kPerson);
  const std::string note = AskForHelp().value()["note"];
  EXPECT_TRUE(note.starts_with(
      "A person had control and has given it back since your last call. A "
      "blindfold is still on"))
      << note;
}

TEST_F(HelpCommandsTest, AskingRightAfterAPersonWasThereSaysSo) {
  TakeControl();
  GiveControl();
  const std::string note = AskForHelp().value()["note"];
  EXPECT_TRUE(note.starts_with(
      "A person had control and has given it back since your last call."))
      << note;
  Ask("help.withdraw", InSession());
  EXPECT_EQ(AskForHelp().value()["note"],
            "Nobody has taken control yet. Wait with until \"help-ended\".")
      << "it knows now";
}

// As somebody who signs in and is done then.
TEST_F(HelpCommandsTest, WhatAPersonHasBegunGoesOnWhenTheyGiveControl) {
  TakeControl();
  CallAnswer going;
  registry_->Call("mcp", kPerson, "tab.goto",
                  {{"tab", tab_}, {"url", "http://b/"}}, going.Function());
  registry_->Call("mcp", kPerson, "control.give", InSession(),
                  [](const CommandResult&) {});
  Run();
  Load("Theirs");
  EXPECT_EQ(going.value()["title"], "Theirs");
}

TEST_F(HelpCommandsTest, WaitingEndsWhenThePersonLeaves) {
  TakeControl();
  const CallAnswer ended =
      Ask("wait", {{"session", session_}, {"until", "help-ended"}});
  LetGoOf(services, kPerson);
  Run();
  EXPECT_EQ(ended.value()["state"], "given");
  GoTo("A page");
}

TEST_F(HelpCommandsTest, AnAgentCanGoOnWithoutHelp) {
  AskForHelp();
  EXPECT_EQ(AskForHelp().code(), "already-asked");
  const CallAnswer refused =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/"}});
  EXPECT_EQ(refused.code(), "not-in-control");
  EXPECT_NE(refused.error().message.find("help.withdraw"), std::string::npos);
  EXPECT_EQ(Ask("help.withdraw", InSession()).value()["state"], "withdrawn");
  GoTo("A page");
}

TEST_F(HelpCommandsTest, OnlyAPersonEndsTheBlindfoldOfAPerson) {
  EXPECT_EQ(CallAs(kPerson, "blindfold.on", InSession()).code(),
            "not-in-control");
  TakeControl();
  EXPECT_EQ(CallAs(kPerson, "blindfold.on", InSession()).value()["blindfold"],
            true);
  EXPECT_EQ(Ask("blindfold.off", InSession()).code(), "set-by-person");
  EXPECT_EQ(CallAs(kPerson, "blindfold.off", InSession()).value()["blindfold"],
            false);
}

TEST_F(HelpCommandsTest, NeedsASession) {
  for (const char* command :
       {"help.status", "help.withdraw", "blindfold.on", "blindfold.off"}) {
    EXPECT_EQ(Ask(command, {{"session", "s-1"}}).code(), "unknown-session");
  }
  Engine().OnClosed("closed");
  Run();
  for (const char* command :
       {"help.status", "help.withdraw", "blindfold.on", "blindfold.off"}) {
    EXPECT_EQ(Ask(command, InSession()).code(), "session-ended");
  }
}

TEST(ControlJsonTest, SaysWhatIsMissing) {
  EXPECT_EQ(ControlJson({}), Json({{"state", "none"}}));
  ControlInfo control;
  control.state = ControlState::kWithdrawn;
  control.request = 1;
  control.reason = "x";
  control.asked_by = "claude";
  EXPECT_EQ(ControlJson(control), Json({{"state", "withdrawn"},
                                        {"request", 1},
                                        {"reason", "x"},
                                        {"asked_by", "claude"}}));
  control.actions_dropped = 3;
  EXPECT_EQ(ControlJson(control)["note"],
            "The first 3 of their actions are lost.");
}

// The answer is about the turn that is over, and says nothing of the next one.
TEST_F(HelpCommandsTest, AnAgentThatWaitedHearsOfTheNextTurn) {
  TakeControl();
  const CallAnswer waiting =
      Ask("wait", {{"session", session_}, {"until", "help-ended"}});
  // Before the answer leaves.
  EXPECT_FALSE(services.sharing->GiveControl(kPerson, session_));
  EXPECT_FALSE(services.sharing->TakeControl(kPerson, session_));
  Run();
  EXPECT_EQ(waiting.value()["state"], "given");
  EXPECT_EQ(EventsWith(waiting), std::vector<std::string>{"control.taken"});
}

}  // namespace
}  // namespace t1000
