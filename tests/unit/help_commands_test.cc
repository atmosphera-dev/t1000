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

  EXPECT_EQ(CallAs(kPerson, "help.take", InSession()).value()["asked_by"],
            "claude");
  const CallAnswer taken = Ask("help.status", InSession());
  EXPECT_EQ(taken.value()["state"], "taken");
  EXPECT_EQ(taken.value()["helper"], "Ann");
  EXPECT_EQ(EventsWith(taken), Names{"help.taken"});
  Happen("input.click");
  EXPECT_FALSE(ended);
  EXPECT_EQ(CallAs(kPerson, "help.give-back", InSession()).code(), "");
  ASSERT_EQ(ended.code(), "");
  EXPECT_EQ(ended.value()["state"], "given-back");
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
  CallAs(kPerson, "help.take", InSession());
  Happen("input.text");
  CallAs(kPerson, "help.give-back", InSession());
  ASSERT_EQ(ended.code(), "");
  EXPECT_EQ(ended.value()["state"], "given-back");
  EXPECT_FALSE(ended.value().contains("actions"));
  EXPECT_NE(ended.value()["note"].get<std::string>().find("blindfold hides"),
            std::string::npos);
  EXPECT_EQ(services.sharing->HasBlindfold(session_), false);
}

TEST_F(HelpCommandsTest, NamesTheRequestThatIsGivenBack) {
  AskForHelp();
  Ask("help.withdraw", InSession());
  EXPECT_EQ(AskForHelp().value()["request"], 2);
  EXPECT_EQ(CallAs(kPerson, "help.take", InSession()).value()["request"], 2);
  EXPECT_EQ(
      CallAs(kPerson, "session.list").value()["sessions"][0]["help"]["request"],
      2);
  const auto give_back = [this](const Json& request) {
    return CallAs(kPerson, "help.give-back",
                  {{"session", session_}, {"request", request}})
        .code();
  };
  EXPECT_EQ(give_back(1), "other-request");
  EXPECT_EQ(give_back("2"), "bad-parameters");
  EXPECT_EQ(give_back(2.5), "bad-parameters");
  EXPECT_EQ(Ask("help.status", InSession()).value()["state"], "taken");
  EXPECT_EQ(give_back(2), "");
  // All events of a request have its number, too.
  std::vector<int> numbers;
  for (const Event& event : emitted_) {
    if (event.name.starts_with("help.")) {
      numbers.push_back(event.data["request"]);
    }
  }
  EXPECT_EQ(numbers, (std::vector<int>{1, 1, 2, 2, 2}));
}

TEST_F(HelpCommandsTest, AnAgentCanGoOnWithoutHelp) {
  AskForHelp();
  EXPECT_EQ(AskForHelp().code(), "already-asked");
  const CallAnswer refused =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/"}});
  EXPECT_EQ(refused.code(), "helping");
  EXPECT_NE(refused.error().message.find("help.withdraw"), std::string::npos);
  EXPECT_EQ(Ask("help.withdraw", InSession()).value()["state"], "withdrawn");
  GoTo("A page");
}

TEST_F(HelpCommandsTest, OnlyAPersonEndsTheBlindfoldOfAPerson) {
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

TEST(HelpJsonTest, SaysWhatIsMissing) {
  EXPECT_EQ(HelpJson({}), Json({{"state", "none"}}));
  HelpInfo help;
  help.state = HelpState::kWithdrawn;
  help.number = 1;
  help.reason = "x";
  help.asked_by = "claude";
  EXPECT_EQ(HelpJson(help), Json({{"state", "withdrawn"},
                                  {"request", 1},
                                  {"reason", "x"},
                                  {"asked_by", "claude"}}));
  help.actions_dropped = 3;
  EXPECT_EQ(HelpJson(help)["note"], "The first 3 of their actions are lost.");
}

}  // namespace
}  // namespace t1000
