// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/help_commands.h"

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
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
    return Ask("help.ask",
               {{"session", session_}, {"reason", "Log in."}, {"seconds", 0}});
  }

  // Journal observers post the wait's completion before this task, which runs
  // before the registry delivers that completion.
  void BlindfoldAfterHelpResult(const CallAnswer& answer) {
    services.journals->AddObserver(
        [this, answer](const std::string&, const JournalEntry& entry) {
          if (entry.event.kind == "control.given") {
            core_->Post([this, answer] {
              EXPECT_FALSE(answer);
              EXPECT_FALSE(services.sharing->TurnBlindfoldOn(kAgent, session_));
            });
          }
        });
  }

  void ExpectHiddenHelp(const CallAnswer& answer, size_t before) {
    ASSERT_TRUE(answer);
    EXPECT_EQ(answer.code(), "blindfold-changed");
    const Json delivered =
        answer.code().empty() ? answer.value() : ErrorJson(answer.error());
    EXPECT_EQ(delivered.dump().find("input.click"), std::string::npos);
    if (answer.code() == "blindfold-changed") {
      EXPECT_EQ(answer.error().message,
                "A blindfold was just turned on or off. Call this again.");
    }
    for (size_t i = before; i < emitted_.size(); ++i) {
      EXPECT_EQ(emitted_[i].data.dump().find("input.click"), std::string::npos);
    }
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

TEST_F(HelpCommandsTest, AskingWaitsByDefaultUntilControlIsGivenBack) {
  const CallAnswer asked =
      Ask("help.ask", {{"session", session_}, {"reason", "Log in."}});
  EXPECT_FALSE(asked);
  TakeControl();
  Happen("input.click");
  GiveControl();
  ASSERT_EQ(asked.code(), "");
  ASSERT_EQ(asked.value()["state"], "given");
  EXPECT_EQ(asked.value()["actions"][0]["event"], "input.click");
  EXPECT_EQ(EventsWith(asked), Names{});
}

TEST_F(HelpCommandsTest, AskingChecksPrivacyBetweenCompletionAndDelivery) {
  const CallAnswer asked =
      Ask("help.ask", {{"session", session_}, {"reason", "Log in."}});
  TakeControl();
  Happen("input.click");
  const size_t before = emitted_.size();
  BlindfoldAfterHelpResult(asked);
  GiveControl();
  ExpectHiddenHelp(asked, before);
}

TEST_F(HelpCommandsTest, WaitingChecksPrivacyBetweenCompletionAndDelivery) {
  AskForHelp();
  const CallAnswer waited =
      Ask("wait", {{"session", session_}, {"until", "help-ended"}});
  TakeControl();
  Happen("input.click");
  const size_t before = emitted_.size();
  BlindfoldAfterHelpResult(waited);
  GiveControl();
  ExpectHiddenHelp(waited, before);
}

TEST_F(HelpCommandsTest, StatusChecksPrivacyBetweenCompletionAndDelivery) {
  TakeControl();
  Happen("input.click");
  GiveControl();
  CallAnswer status;
  registry_->Call("mcp", kAgent, "help.status", InSession(), status.Function());
  const size_t before = emitted_.size();
  core_->Post([this, status] {
    EXPECT_FALSE(status);
    EXPECT_FALSE(services.sharing->TurnBlindfoldOn(kAgent, session_));
  });
  Run();
  ExpectHiddenHelp(status, before);
}

TEST_F(HelpCommandsTest, StatusDoesNotRepeatCompletedActionsInEvents) {
  TakeControl();
  Happen("input.click");
  GiveControl();
  const CallAnswer status = Ask("help.status", InSession());
  ASSERT_EQ(status.code(), "");
  ASSERT_EQ(status.value()["actions"].size(), 1u);
  EXPECT_EQ(status.value()["actions"][0]["event"], "input.click");
  EXPECT_EQ(EventsWith(status), Names{});
}

TEST_F(HelpCommandsTest, PrivateHelpCanBeAskedWithoutWaiting) {
  const CallAnswer asked = Ask("help.ask", {{"session", session_},
                                            {"reason", "Log in."},
                                            {"private", true},
                                            {"seconds", 0}});
  ASSERT_EQ(asked.code(), "");
  EXPECT_EQ(asked.value()["state"], "waiting");
  EXPECT_TRUE(services.sharing->HasBlindfold(session_));
}

TEST_F(HelpCommandsTest, TheBlindfoldIsOnBeforeTheRequestCanBeSeen) {
  const auto hidden = std::make_shared<bool>(false);
  services.journals->AddObserver(
      [sharing = std::weak_ptr(services.sharing), hidden](
          const std::string& session, const JournalEntry& entry) {
        if (entry.event.kind == "help.asked") {
          if (const auto owner = sharing.lock()) {
            *hidden = owner->HasBlindfold(session);
          }
        }
      });
  const CallAnswer asked =
      Ask("help.ask",
          {{"session", session_}, {"reason", "Log in."}, {"private", true}});
  EXPECT_TRUE(*hidden);
  EXPECT_FALSE(asked);
  TakeControl();
  Happen("input.type");
  GiveControl();
  ASSERT_EQ(asked.code(), "");
  EXPECT_EQ(asked.value()["state"], "given");
  EXPECT_FALSE(asked.value().contains("actions"));
  EXPECT_FALSE(services.sharing->HasBlindfold(session_));
}

TEST_F(HelpCommandsTest, ARefusalLeavesNoNewBlindfoldOrRequest) {
  const Json parameters = {{"session", session_},
                           {"reason", "Log in."},
                           {"private", true},
                           {"seconds", 0}};
  EXPECT_EQ(CallAs(kPerson, "help.ask", parameters).code(), "only-agents");
  EXPECT_FALSE(services.sharing->HasBlindfold(session_));
  EXPECT_EQ(services.sharing->Control(kAgent, session_).state,
            ControlState::kNone);
  Json invalid = parameters;
  invalid["seconds"] = 51;
  EXPECT_EQ(Ask("help.ask", invalid).code(), "bad-parameters");
  EXPECT_FALSE(services.sharing->HasBlindfold(session_));
  EXPECT_EQ(services.sharing->Control(kAgent, session_).state,
            ControlState::kNone);
  AskForHelp();
  EXPECT_EQ(Ask("help.ask", parameters).code(), "already-asked");
  EXPECT_FALSE(services.sharing->HasBlindfold(session_));
  EXPECT_EQ(services.sharing->Control(kAgent, session_).request, 1u);
}

TEST_F(HelpCommandsTest, PrivateHelpForAnUnknownOrEndedSessionDoesNotChangeIt) {
  Json parameters = {{"session", "s-missing"},
                     {"reason", "Log in."},
                     {"private", true},
                     {"seconds", 0}};
  EXPECT_EQ(Ask("help.ask", parameters).code(), "unknown-session");
  EXPECT_FALSE(services.sharing->AnyBlindfold());
  Engine().OnClosed("closed");
  Run();
  parameters["session"] = session_;
  EXPECT_EQ(Ask("help.ask", parameters).code(), "session-ended");
  EXPECT_FALSE(services.sharing->AnyBlindfold());
  EXPECT_EQ(services.sharing->Control(kAgent, session_).state,
            ControlState::kNone);
}

TEST_F(HelpCommandsTest,
       GivesControlStateAtTheDefaultDeadlineWithoutWithdrawing) {
  const CallAnswer asked =
      Ask("help.ask", {{"session", session_}, {"reason", "Log in."}});
  Pass(std::chrono::seconds(49));
  EXPECT_FALSE(asked);
  Pass(std::chrono::seconds(1));
  ASSERT_EQ(asked.code(), "");
  EXPECT_EQ(asked.value()["state"], "waiting");
  EXPECT_EQ(
      asked.value()["note"],
      "Nobody has given control back yet. Wait with until \"help-ended\".");
  EXPECT_EQ(services.sharing->Control(kAgent, session_).state,
            ControlState::kWaiting);
}

TEST_F(HelpCommandsTest,
       CancellationEndsOnlyTheWaitAndWithdrawalEndsTheRequest) {
  const CallAnswer cancelled =
      Ask("help.ask", {{"session", session_}, {"reason", "Log in."}});
  registry_->Cancel("mcp", last_call_);
  Run();
  EXPECT_EQ(cancelled.code(), "cancelled");
  EXPECT_EQ(services.sharing->Control(kAgent, session_).state,
            ControlState::kWaiting);
  Ask("help.withdraw", InSession());
  const CallAnswer withdrawn =
      Ask("help.ask", {{"session", session_}, {"reason", "Look."}});
  Ask("help.withdraw", InSession());
  EXPECT_EQ(withdrawn.value()["state"], "withdrawn");
}

TEST_F(HelpCommandsTest, AReplyAtTheDeadlineDoesNotCallGivenControlMissing) {
  const CallAnswer asked =
      Ask("help.ask", {{"session", session_}, {"reason", "Log in."}});
  TakeControl();
  Happen("input.click");
  services.core->PostDelayed(std::chrono::seconds(50), [this] {
    EXPECT_FALSE(services.sharing->GiveControl(kPerson, session_));
  });
  Pass(std::chrono::seconds(50));
  ASSERT_EQ(asked.code(), "");
  EXPECT_EQ(asked.value()["state"], "given");
  EXPECT_EQ(asked.value()["note"].get<std::string>().find("Nobody"),
            std::string::npos);
  ASSERT_EQ(asked.value()["actions"].size(), 1u);
  EXPECT_EQ(asked.value()["actions"][0]["event"], "input.click");
  EXPECT_EQ(EventsWith(asked), Names{});
}

TEST_F(HelpCommandsTest, ADeadlineAnswerStillNamesOnlyTheTurnItWaitedFor) {
  const CallAnswer asked =
      Ask("help.ask", {{"session", session_}, {"reason", "Log in."}});
  TakeControl();
  Happen("input.click");
  services.core->PostDelayed(std::chrono::seconds(50), [this] {
    EXPECT_FALSE(services.sharing->GiveControl(kPerson, session_));
    EXPECT_FALSE(services.sharing->TakeControl(kPerson, session_));
  });
  Pass(std::chrono::seconds(50));
  ASSERT_EQ(asked.code(), "");
  EXPECT_EQ(asked.value()["state"], "given");
  ASSERT_EQ(asked.value()["actions"].size(), 1u);
  EXPECT_EQ(asked.value()["actions"][0]["event"], "input.click");
  EXPECT_EQ(EventsWith(asked), Names{"control.taken"});
}

TEST_F(HelpCommandsTest, ADeadlineAnswerChecksPrivacyBeforeDelivery) {
  const CallAnswer asked =
      Ask("help.ask", {{"session", session_}, {"reason", "Log in."}});
  TakeControl();
  Happen("input.click");
  const size_t before = emitted_.size();
  services.core->PostDelayed(std::chrono::seconds(50), [this, asked] {
    EXPECT_FALSE(services.sharing->GiveControl(kPerson, session_));
    core_->Post([this, asked] {
      EXPECT_FALSE(asked);
      EXPECT_FALSE(services.sharing->TurnBlindfoldOn(kAgent, session_));
    });
  });
  Pass(std::chrono::seconds(50));
  ExpectHiddenHelp(asked, before);
}

TEST_F(HelpCommandsTest, ADeadlineWhileTakenKeepsItsHelpfulNote) {
  const CallAnswer asked =
      Ask("help.ask", {{"session", session_}, {"reason", "Log in."}});
  TakeControl();
  Happen("input.click");
  Pass(std::chrono::seconds(50));
  ASSERT_EQ(asked.code(), "");
  EXPECT_EQ(asked.value()["state"], "taken");
  EXPECT_FALSE(asked.value().contains("actions"));
  EXPECT_EQ(
      asked.value()["note"],
      "Nobody has given control back yet. Wait with until \"help-ended\".");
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

TEST(ControlJsonTest, ControlResultTellsOnlyItsActionsAndPastControlEvents) {
  ControlInfo control;
  control.state = ControlState::kGiven;
  control.end_entry = 8;
  control.actions = {{5, {"input.click", "t-1", {}}}};
  const CommandResult result = DescribeControlResult(control);
  EXPECT_EQ(result.value, ControlJson(control));
  ASSERT_TRUE(result.tells);
  EXPECT_TRUE(result.tells({5, {"input.click", "t-1", {}}}));
  EXPECT_FALSE(result.tells({6, {"input.type", "t-1", {}}}));
  EXPECT_TRUE(result.tells({3, {"help.asked", "", {}}}));
  EXPECT_TRUE(result.tells({8, {"control.given", "", {}}}));
  EXPECT_FALSE(result.tells({9, {"control.taken", "", {}}}));
  EXPECT_FALSE(result.tells({10, {"help.asked", "", {}}}));
  EXPECT_FALSE(result.tells({7, {"download.ended", "t-1", {}}}));
  const CommandResult waiting = DescribeControlResult({});
  ASSERT_TRUE(waiting.tells);
  EXPECT_FALSE(waiting.tells({1, {"control.taken", "", {}}}));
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
