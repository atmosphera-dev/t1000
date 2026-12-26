// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What the blindfold and a person's help mean for each command of the core.
#include "commands/session_guard.h"

#include <gtest/gtest.h>

#include <chrono>
#include <ostream>
#include <set>
#include <string>
#include <vector>

#include "session_command_test.h"

namespace t1000 {
namespace {

using Names = std::vector<std::string>;

// It is on the test's page, in its title, and in an event about it.
constexpr char kSecret[] = "hunter2";

struct CommandCase {
  std::string name;
  PageUse page_use;
  Json parameters;        // "TAB", "SESSION" and "POPUP" stand for the test's.
  std::string code = "";  // Of the call without any blindfold or help.
  bool sees_too = false;  // It acts, but a blindfold keeps agents from it.
};

void PrintTo(const CommandCase& command, std::ostream* out) {
  *out << command.name;
}

// A new command needs its line here: what may it tell under a blindfold?
const std::vector<CommandCase> kCommands = {
    {"blindfold.off", PageUse::kNone, {{"session", "SESSION"}}},
    {"blindfold.on", PageUse::kNone, {{"session", "SESSION"}}},
    {"clipboard.read", PageUse::kSee, {{"session", "SESSION"}}},
    {"clipboard.write", PageUse::kAct, {{"session", "SESSION"}, {"text", "x"}}},
    {"command.list", PageUse::kNone, Json::object()},
    {"console.read", PageUse::kSee, {{"tab", "TAB"}}},
    {"download.list", PageUse::kSee, {{"session", "SESSION"}}},
    {"download.read", PageUse::kSee, {{"session", "SESSION"}, {"download", 1}}},
    {"download.remove",
     PageUse::kAct,
     {{"session", "SESSION"}, {"download", 1}}},
    {"element.read",
     PageUse::kSee,
     {{"tab", "TAB"}, {"ref", "e1"}},
     "stale-reference"},
    {"events.read", PageUse::kFilter, {{"session", "SESSION"}}},
    {"files.answer",
     PageUse::kAct,
     {{"session", "SESSION"},
      {"picker", 1},
      {"files", Json::array({{{"name", "a.txt"}, {"text", "x"}}})}}},
    {"files.refuse", PageUse::kAct, {{"session", "SESSION"}, {"picker", 1}}},
    {"help.ask",
     PageUse::kNone,
     {{"session", "SESSION"}, {"reason", "Log in."}}},
    {"help.give-back", PageUse::kNone, {{"session", "SESSION"}}, "only-people"},
    {"help.status", PageUse::kFilter, {{"session", "SESSION"}}},
    {"help.take", PageUse::kNone, {{"session", "SESSION"}}, "only-people"},
    {"help.withdraw",
     PageUse::kNone,
     {{"session", "SESSION"}},
     "no-help-request"},
    {"login.answer",
     PageUse::kAct,
     {{"tab", "TAB"}, {"user", "ann"}, {"password", "x"}},
     "no-login"},
    {"network.list", PageUse::kSee, {{"tab", "TAB"}}},
    {"network.read",
     PageUse::kSee,
     {{"tab", "TAB"}, {"request", "r1"}},
     "unknown-request"},
    {"page.act",
     PageUse::kAct,
     {{"tab", "TAB"}, {"ref", "e1"}, {"action", "press"}, {"read", true}}},
    {"page.click",
     PageUse::kAct,
     {{"tab", "TAB"}, {"x", 1}, {"y", 1}, {"read", true}}},
    {"page.drag",
     PageUse::kAct,
     {{"tab", "TAB"}, {"x", 1}, {"y", 1}, {"to_x", 2}, {"to_y", 2}}},
    {"page.measure", PageUse::kSee, {{"tab", "TAB"}}, "no-answer"},
    {"page.press", PageUse::kAct, {{"tab", "TAB"}, {"keys", "Enter"}}},
    {"page.read", PageUse::kSee, {{"tab", "TAB"}}},
    // The page of these tests has no developer tools.
    {"page.run",
     PageUse::kAct,
     {{"tab", "TAB"}, {"script", "1"}},
     "refused",
     true},
    {"page.screenshot", PageUse::kSee, {{"tab", "TAB"}}},
    {"page.scroll", PageUse::kAct, {{"tab", "TAB"}, {"down", 9}}},
    {"page.type", PageUse::kAct, {{"tab", "TAB"}, {"text", "x"}}},
    {"popup.accept", PageUse::kAct, {{"popup", "POPUP"}}},
    {"popup.refuse", PageUse::kAct, {{"popup", "POPUP"}}},
    {"session.close", PageUse::kNone, {{"session", "SESSION"}}},
    {"session.list", PageUse::kFilter, Json::object()},
    {"session.open", PageUse::kNone, Json::object()},
    {"session.protection", PageUse::kNone, {{"session", "SESSION"}}},
    {"tab.back", PageUse::kAct, {{"tab", "TAB"}, {"read", true}}},
    {"tab.close", PageUse::kNone, {{"tab", "TAB"}}},
    // The tab of these tests has no developer tools.
    {"tab.emulate",
     PageUse::kAct,
     {{"tab", "TAB"}, {"color_scheme", "dark"}},
     "refused"},
    {"tab.forward", PageUse::kAct, {{"tab", "TAB"}, {"read", true}}},
    {"tab.goto",
     PageUse::kAct,
     {{"tab", "TAB"}, {"url", "http://b/"}, {"read", true}}},
    {"tab.open", PageUse::kNone, {{"session", "SESSION"}}},
    {"tab.reload", PageUse::kAct, {{"tab", "TAB"}, {"read", true}}},
    {"tab.resize",
     PageUse::kAct,
     {{"tab", "TAB"}, {"width", 300}, {"height", 200}}},
    {"tab.stop", PageUse::kAct, {{"tab", "TAB"}, {"read", true}}},
    {"wait",
     PageUse::kFilter,
     {{"tab", "TAB"}, {"until", "element"}, {"text", kSecret}}},
};

class SessionGuardTest : public SessionCommandTest,
                         public testing::WithParamInterface<CommandCase> {
 protected:
  void SetUp() override {
    OpenTab();
    const auto requests = engine->sessions[0]->requests();
    requests->OnDownload(1, "d", {kSecret, "text/plain", "http://a/"});
    requests->OnDownloadBytes("d", 0, kSecret);
    requests->OnDownloadComplete("d");
    requests->OnFilePicker(1, 1, {}, [](const auto&) {});
    ClipboardContents copied;
    copied.formats["text/plain"] = kSecret;
    requests->OnClipboardWrite(1, {}, copied,
                               *requests->OnClipboardOffer(1, {}));
    Engine().OnPopupOffered(1, 1, "http://b/");
    Run();
    popup_ = services.journals->Read(session_, 0)
                 .entries.back()
                 .event.details.at("popup");
    GoTo(kSecret, ThePage());
    Engine().OnNavigationState(1, {"http://a/", true, true, false});
    Draw(1280, 800);
    Ask("page.read", {{"tab", tab_}});
  }

  static std::vector<Element> ThePage() {
    return {Make(2, "button", kSecret).With([](PageNode& node) {
      node.actions = {"default"};
    })};
  }

  Json Parameters() const {
    Json parameters = GetParam().parameters;
    for (auto& [name, value] : parameters.items()) {
      if (value == "TAB") {
        value = tab_;
      } else if (value == "SESSION") {
        value = session_;
      } else if (value == "POPUP") {
        value = popup_;
      }
    }
    return parameters;
  }

  // Lets the engine finish what the call has started.
  void FinishWork() {
    if (GetParam().name == "session.open") {
      Engine(1).OnPrepared({}, {});
      Engine(1).OnStateChanged("ACTIVE");
    } else if (GetParam().name == "tab.open") {
      Engine().OnViewReady(2);
    } else if (GetParam().name == "popup.accept") {
      Engine().OnViewReady(2);
    } else if (GetParam().name == "tab.close") {
      Engine().OnViewClosed(1, "closed");
    } else if (GetParam().name == "session.close") {
      Engine().OnClosed("closed");
    } else if (GetParam().name == "tab.goto" || GetParam().name == "tab.back" ||
               GetParam().name == "tab.forward" ||
               GetParam().name == "tab.reload") {
      Load(kSecret, ThePage());
    } else if (GetParam().name == "tab.resize") {
      Engine().OnViewResized(1, {300, 200, 1});
    }
    Run();
    AcceptInput();
    Pass(std::chrono::seconds(1));  // Until pages and pictures have settled.
    Pass(std::chrono::seconds(60));
  }

  // An event about the page that no agent has been told of yet.
  void HappenSecretly() {
    services.sharing->Note(session_, services.sharing->Period(session_),
                           {"download.started", tab_, {{"name", kSecret}}});
    Run();
  }

  static bool HasSecret(const Json& json) {
    return ToText(json).find(kSecret) != std::string::npos;
  }
  static bool HasSecret(const CallAnswer& answer) {
    return HasSecret(answer.code().empty() ? answer.value()
                                           : ErrorJson(answer.error()));
  }
  // Whether any event but the first |before| ones tells it to plugins.
  bool EmittedSecret(size_t before) const {
    for (size_t i = before; i < emitted_.size(); ++i) {
      if (HasSecret(emitted_[i].data)) {
        return true;
      }
    }
    return false;
  }

  std::string popup_;

  void TurnOn() {
    services.sharing->TurnBlindfoldOn(kPerson, session_);
    Run();
  }
  void TurnOff() {
    services.sharing->TurnBlindfoldOff(kPerson, session_);
    Run();
    DescribeAgain();
  }
};

TEST_P(SessionGuardTest, TellsEverythingWithoutABlindfold) {
  HappenSecretly();
  const CallAnswer answer = Ask(GetParam().name, Parameters());
  FinishWork();
  EXPECT_EQ(answer.code(), GetParam().code);
  // The tests below prove something only where there is a secret to tell: with
  // the new events, except in the answers of these.
  const std::set<std::string> without = {"blindfold.on", "command.list",
                                         "session.close", "session.open"};
  EXPECT_EQ(HasSecret(answer), !without.contains(GetParam().name));
}

TEST_P(SessionGuardTest, TellsNothingUnderABlindfold) {
  HappenSecretly();
  TurnOn();
  const size_t before = emitted_.size();
  const CallAnswer answer = Ask(GetParam().name, Parameters());
  FinishWork();
  EXPECT_FALSE(HasSecret(answer));
  EXPECT_FALSE(EmittedSecret(before));
  if (GetParam().page_use == PageUse::kSee) {
    EXPECT_EQ(answer.code(), "blindfolded");
  } else if (GetParam().sees_too) {
    EXPECT_EQ(answer.code(), "blindfolded");
  } else if (GetParam().page_use == PageUse::kAct) {
    EXPECT_TRUE(answer.value().contains("not_told"));
  }
}

TEST_P(SessionGuardTest, TellsNothingIfABlindfoldStartsBeforeTheAnswer) {
  HappenSecretly();
  CallAnswer answer;
  registry_->Call("mcp", kAgent, GetParam().name, Parameters(),
                  answer.Function());
  // Runs after the handler, and before the answer leaves.
  size_t before = 0;
  core_->Post([&] {
    before = emitted_.size();
    services.sharing->TurnBlindfoldOn(kPerson, session_);
  });
  Run();
  if (answer.code() == "none") {
    FinishWork();
  }
  if (GetParam().page_use == PageUse::kSee) {
    // Also without a secret in it that could be found, like a picture.
    EXPECT_EQ(answer.code(), "blindfolded");
  }
  EXPECT_FALSE(HasSecret(answer));
  EXPECT_FALSE(EmittedSecret(before));
}

TEST_P(SessionGuardTest, TellsNothingOfABlindfoldThatIsOver) {
  TurnOn();
  const CallAnswer answer = Ask(GetParam().name, Parameters());
  if (answer.code() != "none") {
    return;  // Answered under the blindfold. The tests above cover that.
  }
  const size_t before = emitted_.size();
  TurnOff();
  FinishWork();
  if (GetParam().page_use == PageUse::kSee) {
    EXPECT_EQ(answer.code(), "blindfolded");
  }
  EXPECT_FALSE(HasSecret(answer));
  EXPECT_FALSE(EmittedSecret(before));
}

TEST_P(SessionGuardTest, OnlyActionsWaitForAPersonWhoHelps) {
  services.sharing->AskForHelp(kAgent, session_, "Log in.");
  const CallAnswer answer = Ask(GetParam().name, Parameters());
  FinishWork();
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer.code() == "helping", GetParam().page_use == PageUse::kAct);
}

// Between the check of a call and its work there is a task or more.
TEST_P(SessionGuardTest, NoActionTakesEffectOnceAPersonHelps) {
  const auto& session = *engine->sessions[0];
  const auto calls = session.calls;
  const size_t inputs = session.inputs.size();
  CallAnswer answer;
  registry_->Call("mcp", kAgent, GetParam().name, Parameters(),
                  answer.Function());
  core_->Post([&] {
    services.sharing->AskForHelp({"codex"}, session_, "Log in.");
    services.sharing->TakeHelp(kPerson, session_);
  });
  Run();
  if (GetParam().page_use != PageUse::kAct) {
    EXPECT_NE(answer.code(), "helping");
    return;
  }
  EXPECT_EQ(answer.code(), "helping");
  EXPECT_EQ(session.calls, calls);
  EXPECT_EQ(session.inputs.size(), inputs);
  EXPECT_EQ(CallAs(kPerson, "clipboard.read", {{"session", session_}})
                .value()["text"],
            kSecret);
  EXPECT_EQ(CallAs(kPerson, "download.list", {{"session", session_}})
                .value()["downloads"]
                .size(),
            1u);
  EXPECT_EQ(
      CallAs(kPerson, "files.refuse", {{"session", session_}, {"picker", 1}})
          .code(),
      "")
      << "it still waits";
}

std::string TestName(const testing::TestParamInfo<CommandCase>& info) {
  std::string name = info.param.name;
  for (char& character : name) {
    if (character == '.' || character == '-') {
      character = '_';
    }
  }
  return name;
}

INSTANTIATE_TEST_SUITE_P(EveryCommand,
                         SessionGuardTest,
                         testing::ValuesIn(kCommands),
                         TestName);

class SessionGuardRulesTest : public SessionCommandTest {
 protected:
  void SetUp() override {
    OpenTab();
    GoTo("Shop", {Make(2, "button", "Buy")});
  }
};

TEST_F(SessionGuardRulesTest, TheListAboveHasEveryCommand) {
  Names expected;
  for (const CommandCase& command : kCommands) {
    expected.push_back(command.name);
  }
  Names found;
  for (const auto& command : registry_->List()) {
    found.push_back(command->name);
    for (const CommandCase& known : kCommands) {
      if (known.name == command->name) {
        EXPECT_EQ(command->page_use, known.page_use) << known.name;
      }
    }
  }
  EXPECT_EQ(found, expected);
}

TEST_F(SessionGuardRulesTest, PeopleSeeAndActAllTheTime) {
  EXPECT_EQ(Ask("help.ask", {{"session", session_}, {"reason", "x"}}).code(),
            "");
  Blindfold(true);
  const Json list = CallAs(kPerson, "session.list").value()["sessions"];
  EXPECT_EQ(list[0]["blindfold"], true);
  EXPECT_EQ(list[0]["tabs"][0]["title"], "Shop");
  const CallAnswer page =
      CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  Load("Bank");
  EXPECT_EQ(page.value()["title"], "Bank");
}

TEST_F(SessionGuardRulesTest, NamesWhatIsNotThere) {
  EXPECT_EQ(Ask("tab.goto", {{"tab", "t-1"}, {"url", "http://b/"}}).code(),
            "unknown-tab");
  EXPECT_EQ(Ask("events.read", {{"session", "s-1"}}).code(), "unknown-session");
  Engine().OnClosed("failed");
  Run();
  const CallAnswer late =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  EXPECT_EQ(late.code(), "session-ended");
  EXPECT_NE(late.error().message.find("it crashed"), std::string::npos);
  EXPECT_EQ(EventsWith(late), Names{"session.ended"});
  EXPECT_EQ(EventsWith(Ask("help.status", {{"session", session_}})), Names{});
}

TEST_F(SessionGuardRulesTest, PluginsHearNoParametersOrResultsUnderABlindfold) {
  Blindfold(true);
  emitted_.clear();
  // Nobody knows what a call without a session is about.
  for (const std::string command : {"help.status", "session.list", "no.such"}) {
    CallAs(kPerson, command,
           command == "session.list" ? Json::object()
                                     : Json{{"session", session_}});
  }
  ASSERT_EQ(emitted_.size(), 6u);
  for (Event& event : emitted_) {
    EXPECT_EQ(event.data["hidden"], true);
    for (const char* key : {"parameters", "result", "error"}) {
      EXPECT_FALSE(event.data.contains(key)) << event.name << " " << key;
    }
    EXPECT_TRUE(event.data.contains(
        event.name == "call.started" ? "command" : "duration_ms"));
  }
  Blindfold(false);
  emitted_.clear();
  Ask("help.status", {{"session", session_}});
  EXPECT_EQ(emitted_.at(0).data["parameters"]["session"], session_);
  EXPECT_EQ(emitted_.at(1).data["result"]["state"], "none");
}

TEST_F(SessionGuardRulesTest, PeopleHearWhatABlindfoldHides) {
  Blindfold(true);
  emitted_.clear();
  people_heard_.clear();
  Happen("download.started");
  Engine().OnCursorChanged(1, "pointer");
  Run();
  EXPECT_TRUE(emitted_.empty());
  ASSERT_EQ(people_heard_.size(), 2u);
  EXPECT_EQ(people_heard_[0].name, "download.started");
  EXPECT_EQ(people_heard_[0].data,
            Json({{"session", session_}, {"tab", tab_}}));
  EXPECT_EQ(people_heard_[1].name, "tab.cursor");
  people_heard_.clear();
  CallAs(kPerson, "help.status", {{"session", session_}});
  ASSERT_EQ(people_heard_.size(), 2u);
  EXPECT_EQ(people_heard_[0].data["parameters"]["session"], session_);
  EXPECT_EQ(people_heard_[1].data["result"]["state"], "none");
  for (const Event& event : people_heard_) {
    EXPECT_FALSE(event.data.contains("hidden"));
  }
  // In their place among the entries of the journal.
  people_heard_.clear();
  services.sharing->TurnBlindfoldOff(kAgent, session_);
  services.sharing->TurnBlindfoldOn(kAgent, session_);
  Happen("a.b");
  ASSERT_EQ(people_heard_.size(), 3u);
  EXPECT_EQ(people_heard_[2].name, "a.b");
}

// The browser drops a request that comes while it loads its error page again.
TEST_F(SessionGuardRulesTest, ARequestIsSentAgainOnlyIfItsCallerMayStillAct) {
  const Json to_b = {{"tab", tab_}, {"url", "http://b/"}};
  const auto sent = [this] {
    const auto& calls = engine->sessions[0]->calls;
    return std::count(calls.begin(), calls.end(), "go http://b/");
  };
  const auto drop = [this] {
    Engine().OnNavigationComplete(1, ++request_, 0, kNavigationAborted);
    Run();
  };
  Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/"}});
  Load("", {}, -102);
  const CallAnswer loaded = Ask("tab.goto", to_b);
  drop();
  EXPECT_EQ(sent(), 2);
  Load("", {}, -102);
  EXPECT_NE(loaded.code(), "helping");

  const CallAnswer refused = Ask("tab.goto", to_b);
  Ask("help.ask", {{"session", session_}, {"reason", "x"}});
  CallAs(kPerson, "help.take", {{"session", session_}});
  drop();
  EXPECT_EQ(sent(), 3) << "the page would go away under the person";
  EXPECT_EQ(refused.code(), "helping");
  Ask("help.withdraw", {{"session", session_}});
  const CallAnswer reload = Ask("tab.reload", {{"tab", tab_}});
  Ask("help.ask", {{"session", session_}, {"reason", "x"}});
  CallAs(kPerson, "help.take", {{"session", session_}});
  drop();
  EXPECT_EQ(Asked("reload"), 1);
  EXPECT_EQ(reload.code(), "helping");
  // It is the agent that may not.
  const CallAnswer of_person = CallAs(kPerson, "tab.goto", to_b);
  drop();
  EXPECT_EQ(sent(), 5);
  Load("B");
  EXPECT_EQ(of_person.code(), "");
}

TEST_F(SessionGuardRulesTest, LetsGoOfACallerThatHasLeft) {
  Ask("help.ask", {{"session", session_}, {"reason", "x"}});
  CallAs(kPerson, "help.take", {{"session", session_}});
  // Holds a button, as a viewer does while somebody drags.
  Draw(1280, 800);
  services.manager->SendInput(tab_, InputCaller(kPerson),
                              HoldButton{{1, 2}, MouseButton::kLeft, true},
                              [](const InputResult&) {});
  Run();
  AcceptInput();
  const size_t sent = engine->sessions[0]->inputs.size();
  LetGoOf(services, kPerson);
  EXPECT_GT(engine->sessions[0]->inputs.size(), sent) << "in the same task";
  Run();
  AcceptInput();
  EXPECT_EQ(Ask("help.status", {{"session", session_}}).value()["state"],
            "waiting");
  const auto* const release =
      std::get_if<PointerInput>(&engine->sessions[0]->inputs.back().input);
  ASSERT_TRUE(release);
  EXPECT_EQ(release->kind, PointerInput::Kind::kUp);
}

TEST_F(SessionGuardRulesTest, AgentsGetNewEventsOnceWithAnyAnswer) {
  Happen("download.started");
  const Json tab = {{"tab", tab_}, {"until", "loaded"}};
  EXPECT_EQ(EventsWith(Ask("wait", tab)), Names{"download.started"});
  EXPECT_EQ(EventsWith(Ask("wait", tab)), Names{});
  Happen("download.ended");
  const CallAnswer failed = Ask("wait", {{"tab", tab_}, {"until", "element"}});
  EXPECT_EQ(failed.code(), "bad-parameters");
  EXPECT_EQ(EventsWith(failed), Names{"download.ended"});
  // Another agent is told what happens from its first call on.
  EXPECT_EQ(EventsWith(CallAs({"codex"}, "wait", tab)), Names{});
  Happen("popup.opened");
  EXPECT_EQ(EventsWith(CallAs({"codex"}, "wait", tab)), Names{"popup.opened"});
  EXPECT_EQ(EventsWith(Ask("wait", tab)), Names{"popup.opened"});
}

TEST_F(SessionGuardRulesTest, SomeCallersGetNoEvents) {
  Happen("download.started");
  const Json tab = {{"tab", tab_}, {"until", "loaded"}};
  EXPECT_EQ(EventsWith(CallAs(kPerson, "wait", tab)), Names{});
  EXPECT_EQ(EventsWith(Call("wait", tab, "recorder")), Names{});
}

TEST_F(SessionGuardRulesTest, ACancelledCallTakesNoNewsAlong) {
  CallAnswer given_up;
  const uint64_t call = registry_->Call(
      "mcp", kAgent, "wait",
      {{"session", session_}, {"until", "event"}, {"event", "never.comes"}},
      given_up.Function());
  Happen("first.event");
  registry_->Cancel("mcp", call);
  Run();
  ASSERT_TRUE(given_up);
  EXPECT_EQ(EventsWith(given_up), Names{});
  EXPECT_EQ(EventsWith(Ask("page.read", {{"tab", tab_}})),
            Names{"first.event"});
}

TEST_F(SessionGuardRulesTest, NewsThatAPluginPassesOnAreNotLost) {
  CommandDefinition command;
  command.name = "pass.on";
  command.description = "Calls download.read for the caller.";
  command.schema = *ParseJson(R"({"type":"object","properties":{
      "tab":{"type":"string"},"works":{"type":"boolean"}},
      "additionalProperties":false})");
  command.handler = [this](const CommandCall& call, const CommandDone& reply) {
    const bool works = call.parameters["works"];
    registry_->Call(
        "pass", call.caller, works ? "download.list" : "download.read",
        works ? Json{{"session", session_}}
              : Json{{"session", session_}, {"download", 9}},
        [this, reply](const CommandResult& result) {
          services.sharing->Note(session_, 0, {"second.event", tab_, {}});
          reply(result);
        });
  };
  ASSERT_FALSE(registry_->Register(command));
  for (const bool works : {false, true}) {
    Happen("first.event");
    EXPECT_EQ(EventsWith(Ask("pass.on", {{"tab", tab_}, {"works", works}})),
              (Names{"first.event", "second.event"}));
  }
}

TEST_F(SessionGuardRulesTest, ANavigationTellsOnlyOfItsOwnLoad) {
  // Somebody else has loaded a page before.
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  Load("Bank");
  engine->sessions[0]->accepts_urls = false;
  const CallAnswer refused = Ask("tab.goto", {{"tab", tab_}, {"url", "x"}});
  EXPECT_EQ(refused.code(), "url-rejected");
  EXPECT_EQ(EventsWith(refused), Names{"page.loaded"});
  // The page goes on to another one by itself before it is read.
  engine->sessions[0]->accepts_urls = true;
  const CallAnswer moved =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://c/"}, {"read", true}});
  Load("Moved");
  Engine().OnTitleChanged(1, ++document_, "There");
  Engine().OnNavigationComplete(1, 0, document_, 404);
  Show({});
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(moved.value()["status"], 200);
  ASSERT_EQ(EventsWith(moved), Names{"page.loaded"});
  EXPECT_EQ(moved.value()["events"][0]["status"], 404);
}

TEST_F(SessionGuardRulesTest, ALoadJustBeforeANavigationIsNews) {
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  // The load ends when the call has come and the page has not been left yet.
  // Its event is written down only after the call has begun.
  CallAnswer answer;
  registry_->Call("mcp", kAgent, "tab.goto",
                  {{"tab", tab_}, {"url", "http://c/"}}, answer.Function());
  Engine().OnNavigationComplete(1, ++request_, ++document_, 404);
  Run();
  Load("Mine");
  ASSERT_EQ(answer.value()["status"], 200);
  ASSERT_EQ(EventsWith(answer), Names{"page.loaded"});
  EXPECT_EQ(answer.value()["events"][0]["status"], 404);
}

TEST_F(SessionGuardRulesTest, ALateAnswerDoesNotBringBackWhoHasLeft) {
  CallAnswer late;
  registry_->Call(
      "mcp", kAgent, "wait",
      {{"session", session_}, {"until", "event"}, {"event", "second.event"}},
      late.Function());
  Run();
  Happen("first.event");
  LetGoOf(services, kAgent);
  Happen("second.event");
  ASSERT_TRUE(late);
  EXPECT_EQ(EventsWith(late), Names{});
  Happen("third.event");
  // It would be told of the third one if it were still known.
  EXPECT_EQ(EventsWith(Ask("help.status", {{"session", session_}})), Names{});
}

TEST_F(SessionGuardRulesTest, ClosingIsNoNewsForWhoCloses) {
  const CallAnswer tab = Ask("tab.close", {{"tab", tab_}});
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(tab.value(), Json({{"forced", false}}));
  const CallAnswer session = Ask("session.close", {{"session", session_}});
  Engine().OnClosed("closed");
  Run();
  EXPECT_EQ(session.value(), Json({{"forced", false}}));
}

TEST_F(SessionGuardRulesTest, AnswersDoNotRepeatWhatTheyTell) {
  // The load itself, which GoTo() has caused, is not among them.
  EXPECT_EQ(EventsWith(Ask("events.read", {{"session", session_}})), Names{});
  const CallAnswer again =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  Load("Bank");
  EXPECT_EQ(EventsWith(again), Names{});
  EXPECT_EQ(EventsWith(Ask("blindfold.on", {{"session", session_}})), Names{});
  CallAs(kPerson, "blindfold.off", {{"session", session_}});
  EXPECT_EQ(EventsWith(Ask("help.status", {{"session", session_}})),
            Names{"blindfold.off"});
}

}  // namespace
}  // namespace t1000
