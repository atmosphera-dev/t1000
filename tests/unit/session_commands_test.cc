// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/session_commands.h"

#include <gtest/gtest.h>

#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "session/journal_feed.h"
#include "session_command_test.h"

namespace t1000 {
namespace {

// The commands on a real session manager with an engine the test plays.
class SessionCommandsTest : public SessionCommandTest {
 protected:
  // The handle of a new open session.
  std::string OpenSession(const Json& parameters = Json::object(),
                          const ProtectionReached& protection = {
                              "data-writes-denied", "all", "ram", "userns",
                              "a long text"}) {
    const CallAnswer answer = Call("session.open", parameters);
    const size_t session = engine->sessions.size() - 1;
    Engine(session).OnPrepared(protection, {});
    Engine(session).OnStateChanged("ACTIVE");
    Run();
    EXPECT_EQ(answer.code(), "");
    opened_ = answer.value();
    return opened_["session"];
  }

  // The handle of a new open tab in the first session.
  std::string OpenTab(const std::string& session) {
    const CallAnswer answer = Call("tab.open", {{"session", session}});
    Engine(0).OnViewReady(engine->sessions[0]->views.back());
    Run();
    EXPECT_EQ(answer.code(), "");
    return answer.value()["tab"];
  }

  std::vector<std::string> EventNames() {
    std::vector<std::string> names;
    for (const Event& event : emitted_) {
      if (!event.name.starts_with("call.")) {
        names.push_back(event.name);
      }
    }
    return names;
  }

  Json opened_;  // The last answer of session.open.
};

TEST_F(SessionCommandsTest, OpensAPageAndClosesEverything) {
  const std::string session = OpenSession({{"name", "mine"}});
  const std::string tab = OpenTab(session);
  EXPECT_EQ(engine->sessions[0]->calls,
            (std::vector<std::string>{"accept", "create 1280x800"}));

  const CallAnswer page =
      Call("tab.goto", {{"tab", tab}, {"url", "http://a/"}});
  EXPECT_FALSE(page);
  Engine(0).OnTitleChanged(1, 5, "A page");
  Engine(0).OnNavigationComplete(1, 1, 5, 404);
  Run();
  EXPECT_EQ(page.value(), Json({{"status", 404}, {"title", "A page"}}));

  const Json list = Call("session.list").value()["sessions"];
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0]["session"], session);
  EXPECT_EQ(list[0]["name"], "mine");
  EXPECT_EQ(list[0]["storage"], "memory");
  EXPECT_EQ(list[0]["state"], "open");
  EXPECT_EQ(list[0]["unused_seconds"], 0);
  EXPECT_EQ(list[0]["tabs"], Json::array({{{"tab", tab},
                                           {"state", "open"},
                                           {"title", "A page"},
                                           {"url", "http://a/"},
                                           {"asked", true}}}));

  const CallAnswer closed_tab = Call("tab.close", {{"tab", tab}});
  Engine(0).OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(closed_tab.value(), Json({{"forced", false}}));
  const CallAnswer closed = Call("session.close", {{"session", session}});
  Engine(0).OnClosed("closed");
  Run();
  EXPECT_EQ(closed.value(), Json({{"forced", false}}));
  EXPECT_EQ(EventNames(),
            (std::vector<std::string>{"session.opened", "tab.opened",
                                      "tab.address", "tab.title", "page.loaded",
                                      "tab.ended", "session.ended"}));
  EXPECT_EQ(Call("session.close", {{"session", session}}).code(), "");
  EXPECT_EQ(Call("session.list").value()["sessions"], Json::array());
}

TEST_F(SessionCommandTest, AnAgentThatLeavesLeavesItsSessionForAWhile) {
  OpenTab();
  EXPECT_EQ(Ask("session.list").value()["sessions"][0]["yours"], true);
  const Caller other{"codex", CallerKind::kAgent};
  EXPECT_EQ(CallAs(other, "session.list").value()["sessions"][0]["yours"],
            false);
  EXPECT_FALSE(
      CallAs(kPerson, "session.list").value()["sessions"][0].contains("yours"));
  EXPECT_EQ(Ask("caller.leave").value(), Json::object());
  EXPECT_EQ(emitted_.back().name, "call.finished");
  EXPECT_TRUE(
      std::any_of(emitted_.begin(), emitted_.end(), [](const Event& event) {
        return event.name == "caller.gone" && event.data["label"] == "claude";
      }));
  Pass(std::chrono::minutes(30));
  EXPECT_EQ(Asked("close"), 1);
}

TEST_F(SessionCommandTest, OneThatAnotherAgentHasUsedStays) {
  OpenTab();
  const Caller other{"codex", CallerKind::kAgent};
  CallAs(other, "page.read", {{"tab", tab_}});
  Ask("caller.leave");
  Pass(std::chrono::minutes(31));
  EXPECT_EQ(Asked("close"), 0);
}

// Both come at the same moment, after half an hour without use.
TEST_F(SessionCommandTest, AUseCountsHoweverCloseItIsToTheEndOfItsAgent) {
  const Caller other{"codex", CallerKind::kAgent};
  for (const Caller& user : {other, kPerson}) {
    for (const bool is_first : {false, true}) {
      OpenTab();
      const size_t number = engine->sessions.size() - 1;
      const auto closes = [&] {
        const auto& calls = engine->sessions[number]->calls;
        return std::count(calls.begin(), calls.end(), "close");
      };
      Pass(std::chrono::minutes(31));
      const auto use = [&] {
        registry_->Call("mcp", user, "page.read", {{"tab", tab_}}, nullptr);
      };
      if (is_first) {
        use();
      }
      registry_->Call("mcp", kAgent, "caller.leave", Json::object(), nullptr);
      if (!is_first) {
        use();
      }
      Run();
      EXPECT_EQ(closes(), 0) << user.label << is_first;
      Pass(std::chrono::minutes(29));
      EXPECT_EQ(closes(), 0) << user.label << is_first;
      Pass(std::chrono::minutes(1));
      EXPECT_EQ(closes(), user.label == other.label ? 0 : 1) << is_first;
    }
  }
}

// A session of the agent |kAgent|, and what it asks of a new tab there.
class NewTabTest : public SessionCommandTest {
 protected:
  void SetUp() override { OpenTab(); }

  CallAnswer OpenAnother(Json more, const Caller& caller = kAgent) {
    more["session"] = session_;
    return CallAs(caller, "tab.open", more);
  }
  // The view of the new tab is there.
  void Appear() {
    Engine().OnViewReady(engine->sessions[0]->views.back());
    Run();
  }
  // Its page has loaded, or not.
  void Arrive(int status) {
    Engine().OnTitleChanged(2, 1, "Tea");
    Engine().OnNavigationComplete(2, 1, 1, status);
    Run();
  }
  // Those who read wait no longer for what the engine never describes.
  void GiveUp() {
    for (int i = 0; i < 10; ++i) {
      Pass(std::chrono::seconds(1));
    }
  }
};

TEST_F(NewTabTest, GoesToAPageAtOnce) {
  const CallAnswer opened = OpenAnother({{"url", "http://a/"}});
  Appear();
  EXPECT_FALSE(opened) << "the page is on its way";
  Arrive(200);
  ASSERT_EQ(opened.code(), "");
  EXPECT_NE(opened.value()["tab"], tab_);
  EXPECT_EQ(opened.value()["status"], 200);
  EXPECT_EQ(opened.value()["title"], "Tea");
}

TEST_F(NewTabTest, ReturnsThePageIfAsked) {
  const CallAnswer opened = OpenAnother({{"url", "http://a/"}, {"read", true}});
  Appear();
  Arrive(200);
  GiveUp();
  ASSERT_EQ(opened.code(), "");
  EXPECT_EQ(opened.value()["status"], 200);
  EXPECT_NE(opened.value()["text"].get<std::string>().find("Page: \"Tea\""),
            std::string::npos);
  EXPECT_TRUE(opened.value().contains("tab"));
}

TEST_F(NewTabTest, NamesTheTabAlsoIfThePageDoesNotCome) {
  const CallAnswer opened = OpenAnother({{"url", "http://a/"}});
  Appear();
  Arrive(-105);
  ASSERT_EQ(opened.code(), "network-error");
  const std::string tab = opened.error().details["tab"];
  EXPECT_EQ(opened.error().details["status"], -105);
  EXPECT_TRUE(opened.error().message.ends_with(
      "The tab is open all the same: " + tab + "."));
  EXPECT_EQ(Ask("tab.close", {{"tab", tab}}).code(), "none") << "it is there";
}

TEST_F(NewTabTest, DoesNotSayThatATabIsOpenThatSomebodyHasClosed) {
  const CallAnswer opened = OpenAnother({{"url", "http://a/"}});
  Appear();
  Engine().OnViewClosed(engine->sessions[0]->views.back(), "closed");
  Run();
  ASSERT_EQ(opened.code(), "closed");
  EXPECT_EQ(opened.error().message.find("open all the same"),
            std::string::npos);
  EXPECT_TRUE(opened.error().details.contains("tab"));
}

TEST_F(NewTabTest, OpensNoneForAPageThatTheCallerMayNotGoTo) {
  TakeControl();
  const size_t views = engine->sessions[0]->views.size();
  EXPECT_EQ(OpenAnother({{"url", "http://a/"}}).code(), "not-in-control");
  EXPECT_EQ(
      OpenAnother({{"url", "http://a/"}}, {"Bob", CallerKind::kPerson}).code(),
      "not-in-control");
  EXPECT_EQ(engine->sessions[0]->views.size(), views);
}

TEST_F(NewTabTest, TellsNothingOfThePageUnderABlindfold) {
  const CallAnswer opened = OpenAnother({{"url", "http://a/"}, {"read", true}});
  Appear();
  Blindfold(true);
  Arrive(200);
  GiveUp();
  ASSERT_TRUE(opened);
  EXPECT_FALSE(opened.value().contains("text"));
  EXPECT_FALSE(opened.value().contains("title"));
  EXPECT_TRUE(opened.value().contains("tab"));
}

// The page has been read, and the answer is about to leave.
TEST_F(NewTabTest, TellsNothingIfABlindfoldStartsBeforeTheAnswer) {
  const CallAnswer opened = OpenAnother({{"url", "http://a/"}});
  Appear();
  events_->AddObserver([this, on = false](const Event& event) mutable {
    if (event.name == "call.finished" &&
        event.data.contains("/result/title"_json_pointer) && !on) {
      on = true;
      core_->Post(
          [this] { services.sharing->TurnBlindfoldOn(kAgent, session_); });
    }
  });
  Arrive(200);
  ASSERT_TRUE(opened);
  EXPECT_TRUE(services.sharing->HasBlindfold(session_));
  EXPECT_FALSE(opened.value().contains("title"));
  EXPECT_TRUE(opened.value().contains("not_told"));
}

TEST_F(NewTabTest, StopsWaitingForThePageWithItsCaller) {
  const CallAnswer opened = OpenAnother({{"url", "http://a/"}});
  Appear();
  registry_->Cancel("mcp", last_call_);
  Run();
  EXPECT_EQ(opened.code(), "cancelled");
  size_t cancelled = 0;
  for (const Event& event : emitted_) {
    cancelled +=
        event.name == "call.finished" &&
        event.data.value("/error/code"_json_pointer, "") == "cancelled";
  }
  EXPECT_EQ(cancelled, 2u) << "tab.open, and the tab.goto that it has called";
}

TEST_F(NewTabTest, AnEmptyOneSaysHowToGoOn) {
  const Json read = Ask("page.read", {{"tab", tab_}}).value();
  EXPECT_NE(read["text"].get<std::string>().find("There is no page yet."),
            std::string::npos);
  EXPECT_EQ(read["note"], "Go to a page with tab.goto.");
  GoTo("Tea");
  EXPECT_FALSE(Ask("page.read", {{"tab", tab_}}).value().contains("note"));
}

TEST_F(SessionCommandsTest, HasTheButtonsBesideTheAddressBar) {
  const std::string tab = OpenTab(OpenSession());
  Engine(0).OnNavigationState(1, {"", false, false, false});
  const Json in_tab = {{"tab", tab}};
  EXPECT_EQ(Call("tab.back", in_tab).code(), "no-such-page");
  EXPECT_EQ(Call("tab.reload", in_tab).code(), "no-such-page");
  EXPECT_EQ(Call("tab.stop", in_tab).value(), Json({{"was_loading", false}}));

  Engine(0).OnNavigationState(1, {"http://a/", true, true, false});
  uint64_t request = 0;
  for (const auto& [command, call] :
       std::vector<std::pair<std::string, std::string>>{
           {"tab.back", "back"},
           {"tab.forward", "forward"},
           {"tab.reload", "reload"}}) {
    const CallAnswer answer = Call(command, in_tab);
    EXPECT_EQ(engine->sessions[0]->calls.back(), call);
    EXPECT_FALSE(answer);
    ++request;
    Engine(0).OnTitleChanged(1, request, call);
    Engine(0).OnNavigationComplete(1, request, request, 200);
    Engine(0).OnNavigationState(1, {"http://a/", true, true, false});
    Run();
    EXPECT_EQ(answer.value(), Json({{"status", 200}, {"title", call}}));
  }
  const CallAnswer fresh =
      Call("tab.reload", {{"tab", tab}, {"ignore_cache", true}});
  EXPECT_EQ(engine->sessions[0]->calls.back(), "reload without cache");
  const CallAnswer stop = Call("tab.stop", in_tab);
  EXPECT_FALSE(stop);
  Engine(0).OnNavigationComplete(1, ++request, 0, kNavigationAborted);
  Run();
  EXPECT_EQ(fresh.code(), "stopped");
  EXPECT_EQ(stop.value(), Json({{"was_loading", true}}));
  EXPECT_EQ(Call("tab.stop", {{"tab", "t-0"}}).code(), "unknown-tab");
  EXPECT_EQ(DescribeStop({std::nullopt, true, false}).error->code, "no-answer");
}

TEST_F(SessionCommandsTest, SaysInOneWordWhetherASessionIsProtected) {
  const std::string session = OpenSession();
  EXPECT_GT(opened_["seed"], 0);
  opened_.erase("seed");
  EXPECT_EQ(opened_, Json({{"session", session}, {"protected", true}}));
  Call("session.open");  // This one is still starting.
  const Json list = Call("session.list").value()["sessions"];
  ASSERT_EQ(list.size(), 2u);
  EXPECT_EQ(list[0]["protected"], true);
  EXPECT_FALSE(list[0].contains("why_unprotected"));
  EXPECT_EQ(list[1]["protected"], false);
  EXPECT_EQ(list[1]["why_unprotected"], "It has not started yet.");
  EXPECT_EQ(ToText(list).find("a long text"), std::string::npos);
}

TEST_F(SessionCommandsTest, SaysWhyASessionIsNotProtected) {
  OpenSession({{"allow_unprotected", true}}, {"unavailable", "", "", "", ""});
  EXPECT_EQ(opened_["protected"], false);
  EXPECT_EQ(opened_["why_unprotected"],
            "It was opened with allow_unprotected.");
  const Json list = Call("session.list").value()["sessions"];
  EXPECT_EQ(list[0]["why_unprotected"], opened_["why_unprotected"]);
}

TEST_F(SessionCommandsTest, SaysWhenTheBrowserRefusesToHideAds) {
  const auto open = [this](AdBlocking blocking) {
    const CallAnswer opened = Call("session.open");
    const size_t number = engine->sessions.size() - 1;
    Engine(number).OnPrepared({}, {});
    Engine(number).OnAdBlocking(blocking);
    Engine(number).OnStateChanged("ACTIVE");
    Run();
    return opened.value();
  };
  const Json refused = open(AdBlocking::kStandard);
  EXPECT_TRUE(refused.contains("session")) << "it opens all the same";
  EXPECT_TRUE(refused.contains("ad_problem"));
  const Json worked = open(AdBlocking::kAggressive);
  EXPECT_FALSE(worked.contains("ad_problem"));
  const Json list = Call("session.list").value()["sessions"];
  EXPECT_EQ(list[0]["ad_problem"], refused["ad_problem"]);
  EXPECT_FALSE(list[1].contains("ad_problem"));
  const auto mode = [this](const Json& opened) {
    return Call("session.protection", {{"session", opened["session"]}})
        .value()["ad_blocking"];
  };
  EXPECT_EQ(mode(refused), "standard");
  EXPECT_EQ(mode(worked), "aggressive");
}

TEST_F(SessionCommandsTest, SaysThatASessionClosesForLackOfProtection) {
  Call("session.open");
  engine->sessions[0]->accepts = false;
  Engine(0).OnPrepared({"unavailable", "", "", "", ""}, {});
  Run();
  const Json list = Call("session.list").value()["sessions"];
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0]["state"], "closing");
  EXPECT_EQ(list[0]["protected"], false);
  EXPECT_EQ(list[0]["why_unprotected"],
            "This machine cannot protect it, so it is closing.");
}

TEST_F(SessionCommandsTest, TellsTheProtectionInFullWhenAsked) {
  const std::string session = OpenSession();
  EXPECT_EQ(Call("session.protection", {{"session", session}}).value(),
            Json({{"filesystem", "data-writes-denied"},
                  {"process_coverage", "all"},
                  {"scratch", "ram"},
                  {"sandbox", "userns"},
                  {"limits", "a long text"},
                  {"ad_blocking", "none"},
                  {"graphics", {{"draws", "cpu"}, {"why", ""}}}}));
  Engine().OnGraphics({"/dev/dri/renderD128", ""});
  EXPECT_EQ(
      Call("session.protection", {{"session", session}}).value()["graphics"],
      Json({{"draws", "card"}, {"card", "/dev/dri/renderD128"}}));
  EXPECT_EQ(Call("session.protection", {{"session", "s-0"}}).code(),
            "unknown-session");
  Call("session.open");
  const Json list = Call("session.list").value()["sessions"];
  EXPECT_EQ(
      Call("session.protection", {{"session", list[1]["session"]}}).code(),
      "not-ready");
  Call("session.close", {{"session", session}});
  Engine(0).OnClosed("closed");
  Run();
  EXPECT_EQ(Call("session.protection", {{"session", session}}).code(),
            "session-ended");
  // It is of no use to agents, so it is not among their tools.
  for (const auto& command : registry_->List()) {
    if (command->name == "session.protection") {
      EXPECT_EQ(command->audience, Audience::kPerson);
    }
  }
}

TEST_F(SessionCommandsTest, PassesTheOptionsOn) {
  Call("session.open", {{"storage", "stateless"}, {"allow_unprotected", true}});
  EXPECT_EQ(engine->sessions[0]->options.storage, StorageMode::kStateless);
  EXPECT_TRUE(engine->sessions[0]->options.allow_unprotected);
  const std::string session = OpenSession();
  EXPECT_EQ(engine->sessions[1]->options.storage, StorageMode::kMemory);
  EXPECT_FALSE(engine->sessions[1]->options.allow_unprotected);
  Call("tab.open", {{"session", session}, {"width", 300}, {"height", 200}});
  EXPECT_EQ(engine->sessions[1]->calls.back(), "create 300x200");
}

TEST_F(SessionCommandsTest, ChecksTheParametersOfEveryCommand) {
  const std::vector<std::pair<std::string, Json>> wrong = {
      {"session.open", {{"storage", "disk"}}},
      {"session.open", {{"allow_unprotected", "yes"}}},
      {"session.list", {{"session", "s-1"}}},
      {"session.close", Json::object()},
      {"tab.open", Json::object()},
      {"tab.open", {{"session", "s-1"}, {"width", 0}}},
      {"tab.open", {{"session", "s-1"}, {"height", 2147483648u}}},
      {"tab.close", {{"tab", 1}}},
      {"tab.goto", {{"tab", "t-1"}}},
      {"tab.goto", {{"url", "http://a/"}}},
  };
  for (const auto& [command, parameters] : wrong) {
    EXPECT_EQ(Call(command, parameters).code(), "bad-parameters")
        << command << " " << parameters;
  }
}

TEST_F(SessionCommandsTest, NamesUnknownHandles) {
  EXPECT_EQ(Call("session.close", {{"session", "s-1"}}).code(),
            "unknown-session");
  EXPECT_EQ(Call("tab.open", {{"session", "s-1"}}).code(), "unknown-session");
  EXPECT_EQ(Call("tab.close", {{"tab", "t-1"}}).code(), "unknown-tab");
  EXPECT_EQ(Call("tab.goto", {{"tab", "t-1"}, {"url", "http://a/"}}).code(),
            "unknown-tab");
}

std::string CodeOf(const CommandResult& result) {
  EXPECT_TRUE(result.error);
  EXPECT_FALSE(result.error->message.empty());
  return result.error->code;
}

TEST(DescribeOpenedSessionTest, HasACodeForEveryError) {
  const std::vector<std::pair<OpenSessionError, std::string>> codes = {
      {OpenSessionError::kShuttingDown, "shutting-down"},
      {OpenSessionError::kTooManySessions, "too-many-sessions"},
      {OpenSessionError::kNotStarted, "start-rejected"},
      {OpenSessionError::kGuestsUnsupported, "guests-unsupported"},
      {OpenSessionError::kProtectionRefused, "protection-refused"},
      {OpenSessionError::kWrongEngineBuild, "wrong-alloy-build"},
      {OpenSessionError::kFailed, "session-failed"},
      {OpenSessionError::kClosed, "closed"},
  };
  for (const auto& [error, code] : codes) {
    OpenSessionResult opened;
    opened.error = error;
    EXPECT_EQ(CodeOf(DescribeOpenedSession(opened)), code);
  }
}

TEST(DescribeOpenedSessionTest, GivesTheReasonOfTheEngine) {
  OpenSessionResult opened;
  opened.error = OpenSessionError::kFailed;
  opened.engine_reason = "failed";
  EXPECT_EQ(DescribeOpenedSession(opened).error->details,
            Json({{"engine_reason", "failed"}}));
  opened.error = OpenSessionError::kGuestsUnsupported;
  opened.protection.limits = "no user namespaces";
  EXPECT_NE(
      DescribeOpenedSession(opened).error->message.find("no user namespaces"),
      std::string::npos);
}

TEST(DescribeOpenedSessionTest, AnUpdateUnderARunningProcessNeedsARestart) {
  OpenSessionResult opened;
  opened.error = OpenSessionError::kWrongEngineBuild;
  const CommandResult result = DescribeOpenedSession(opened);
  ASSERT_TRUE(result.error);
  EXPECT_EQ(result.error->code, "wrong-alloy-build");
  EXPECT_NE(result.error->message.find("Restart T1000"), std::string::npos);
  EXPECT_NE(result.error->message.find("update"), std::string::npos);
  EXPECT_EQ(result.error->message.find("Install T1000 again"),
            std::string::npos);
}

TEST(DescribeOpenedTabTest, HasACodeForEveryError) {
  const std::vector<std::pair<OpenTabError, std::string>> codes = {
      {OpenTabError::kUnknownSession, "unknown-session"},
      {OpenTabError::kUnknownPopup, "unknown-popup"},
      {OpenTabError::kNotReady, "not-ready"},
      {OpenTabError::kBadSize, "bad-parameters"},
      {OpenTabError::kFailed, "tab-failed"},
      {OpenTabError::kClosed, "closed"},
  };
  for (const auto& [error, code] : codes) {
    OpenTabResult opened;
    opened.error = error;
    EXPECT_EQ(CodeOf(DescribeOpenedTab(opened)), code);
  }
}

TEST(DescribeNavigationTest, HasACodeForEveryError) {
  const std::vector<std::pair<NavigationOutcome, std::string>> codes = {
      {NavigationOutcome::kNetworkError, "network-error"},
      {NavigationOutcome::kAborted, "aborted"},
      {NavigationOutcome::kCrashed, "crashed"},
      {NavigationOutcome::kStopped, "stopped"},
      {NavigationOutcome::kNowhere, "no-such-page"},
      {NavigationOutcome::kSuperseded, "superseded"},
      {NavigationOutcome::kClosed, "closed"},
      {NavigationOutcome::kRejected, "url-rejected"},
      {NavigationOutcome::kNotReady, "not-ready"},
      {NavigationOutcome::kUnknownTab, "unknown-tab"},
  };
  for (const auto& [outcome, code] : codes) {
    NavigationResult navigation;
    navigation.outcome = outcome;
    EXPECT_EQ(CodeOf(DescribeNavigation(navigation)), code);
  }
  // What to do about these depends on what was asked for.
  for (const auto outcome :
       {NavigationOutcome::kAborted, NavigationOutcome::kNowhere}) {
    std::set<std::string> messages;
    for (const auto move :
         {PageMove::kBack, PageMove::kForward, PageMove::kReload}) {
      NavigationResult navigation;
      navigation.outcome = outcome;
      navigation.move = move;
      const CommandResult result = DescribeNavigation(navigation);
      EXPECT_EQ(CodeOf(result), outcome == NavigationOutcome::kAborted
                                    ? "aborted"
                                    : "no-such-page");
      messages.insert(result.error->message);
    }
    EXPECT_EQ(messages.size(),
              outcome == NavigationOutcome::kAborted ? 2u : 3u);
  }
  NavigationResult refused;
  refused.outcome = NavigationOutcome::kNetworkError;
  refused.status = -102;
  EXPECT_EQ(DescribeNavigation(refused).error->details,
            Json({{"status", -102}}));
}

TEST(DescribeJournalEntryTest, HasTheSessionAndTheDetails) {
  const Event event = DescribeJournalEntry(
      "s-1", {3, {"tab.ended", "t-1", {{"reason", "closed"}}, true}});
  EXPECT_EQ(event.name, "tab.ended");
  EXPECT_EQ(event.data, Json({{"session", "s-1"},
                              {"tab", "t-1"},
                              {"number", 3},
                              {"reason", "closed"}}));
}

TEST(DescribeJournalEntryTest, SaysHowALoadEnded) {
  SessionEvent event;
  event.kind = SessionEvent::Kind::kPageLoaded;
  event.tab = "t-1";
  event.status = 404;
  const Event loaded =
      DescribeJournalEntry("s-1", {1, *DescribeForJournal(event)});
  EXPECT_EQ(loaded.name, "page.loaded");
  EXPECT_EQ(loaded.data["status"], 404);
  event.status = -102;
  const Event failed =
      DescribeJournalEntry("s-1", {2, *DescribeForJournal(event)});
  EXPECT_EQ(failed.name, "page.failed");
  EXPECT_EQ(failed.data["error"], -102);
}

TEST(DescribeJournalEntryTest, TellsOfPopups) {
  SessionEvent event;
  event.tab = "t-1";
  event.popup = "p-1";
  event.url = "http://a/";
  event.kind = SessionEvent::Kind::kPopupOffered;
  const Event offered =
      DescribeJournalEntry("s-1", {1, *DescribeForJournal(event)});
  EXPECT_EQ(offered.name, "popup.offered");
  EXPECT_EQ(offered.data, Json({{"session", "s-1"},
                                {"tab", "t-1"},
                                {"number", 1},
                                {"popup", "p-1"},
                                {"url", "http://a/"}}));
  event.kind = SessionEvent::Kind::kPopupEnded;
  const Event ended =
      DescribeJournalEntry("s-1", {2, *DescribeForJournal(event)});
  EXPECT_EQ(ended.name, "popup.ended");
  EXPECT_EQ(ended.data["popup"], "p-1");
}

TEST_F(SessionCommandsTest, TellsOfTheCursorButNotUnderABlindfold) {
  const std::string session = OpenSession();
  const std::string tab = OpenTab(session);
  Engine(0).OnCursorChanged(1, "pointer");
  Run();
  EXPECT_EQ(emitted_.back().name, "tab.cursor");
  EXPECT_EQ(emitted_.back().data,
            Json({{"session", session}, {"tab", tab}, {"cursor", "pointer"}}));
  emitted_.clear();
  // One that is on its way when the blindfold starts, and one under it that is
  // on its way when it ends.
  Engine(0).OnCursorChanged(1, "text");
  services.sharing->TurnBlindfoldOn(kAgent, session);
  Run();
  Engine(0).OnCursorChanged(1, "help");
  services.sharing->TurnBlindfoldOff(kAgent, session);
  Run();
  for (const Event& event : emitted_) {
    EXPECT_NE(event.name, "tab.cursor");
  }
}

// What a viewer hears and sees of a session.
class ViewerNewsTest : public SessionCommandTest {
 protected:
  // The names and texts of the news, of those who may see all or of agents.
  static std::vector<std::string> News(std::vector<Event>& heard) {
    std::vector<std::string> lines;
    for (const Event& event : std::exchange(heard, {})) {
      for (const char* name : {"name", "url", "title"}) {
        if (event.data.contains(name) && event.data.contains("session") &&
            !event.name.starts_with("popup.")) {
          lines.push_back(event.name + " " +
                          event.data[name].get<std::string>());
        }
      }
      if (event.name == "tab.opened") {
        lines.push_back(event.name);
      }
    }
    return lines;
  }
  Json List(const Caller& caller = kPerson) {
    return CallAs(caller, "session.list").value()["sessions"][0];
  }
};

TEST_F(ViewerNewsTest, TellsWhatThereIsToWatch) {
  OpenTab({{"name", "shopping"}});
  EXPECT_FALSE(List()["tabs"][0].contains("url"));
  GoTo("Shop");
  EXPECT_EQ(News(emitted_), (std::vector<std::string>{
                                "session.opened shopping", "tab.opened",
                                "tab.address http://a/", "tab.title Shop"}));
  EXPECT_EQ(List()["tabs"][0]["url"], "http://a/");
  EXPECT_EQ(List()["name"], "shopping");
}

TEST_F(ViewerNewsTest, HidesAddressAndTitleFromAgentsUnderABlindfold) {
  OpenTab();
  GoTo("Shop");
  Blindfold(true, kPerson);
  emitted_.clear();
  people_heard_.clear();
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://bank/"}});
  Load("Bank");
  EXPECT_EQ(News(emitted_), std::vector<std::string>{});
  EXPECT_EQ(
      News(people_heard_),
      (std::vector<std::string>{"tab.address http://bank/", "tab.title Bank"}));
  EXPECT_FALSE(List(kAgent)["tabs"][0].contains("url"));
  EXPECT_EQ(List(kPerson)["tabs"][0]["url"], "http://bank/");
}

TEST_F(ViewerNewsTest, KnowsTheAddressOfAPopup) {
  OpenTab();
  GoTo("Shop");
  Engine().OnPopupOffered(1, 1, "http://pay/");
  Run();
  const std::string popup = services.journals->Read(session_, 0)
                                .entries.back()
                                .event.details.at("popup");
  emitted_.clear();
  Ask("popup.accept", {{"popup", popup}});
  Engine().OnViewReady(2);
  Run();
  EXPECT_EQ(News(emitted_), (std::vector<std::string>{
                                "tab.opened", "tab.address http://pay/"}));
  EXPECT_EQ(List()["tabs"][1]["url"], "http://pay/");
}

TEST_F(ViewerNewsTest, TellsAgentsOfAPopupFromBeforeTheBlindfold) {
  OpenTab();
  GoTo("Shop");
  Engine().OnPopupOffered(1, 1, "http://pay/");
  Run();
  const std::string popup = services.journals->Read(session_, 0)
                                .entries.back()
                                .event.details.at("popup");
  Blindfold(true);
  Blindfold(false);
  emitted_.clear();
  Ask("popup.accept", {{"popup", popup}});
  Engine().OnViewReady(2);
  Run();
  EXPECT_EQ(News(emitted_), (std::vector<std::string>{
                                "tab.opened", "tab.address http://pay/"}));
}

TEST_F(ViewerNewsTest, TellsAgentsATitleThatWasPrivateBefore) {
  OpenTab();
  GoTo("Shop");
  Blindfold(true);
  Load("Bank");
  Blindfold(false);
  emitted_.clear();
  people_heard_.clear();
  Load("Bank");
  EXPECT_EQ(News(emitted_), std::vector<std::string>{"tab.title Bank"});
  Load("Bank");
  EXPECT_EQ(News(emitted_), std::vector<std::string>{}) << "no news";
}

TEST_F(ViewerNewsTest, KeepsAddressesFromUnderABlindfoldForPeople) {
  OpenTab();
  GoTo("Shop");
  Blindfold(true, kPerson);
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://bank/"}});
  Load("Bank");
  Engine().OnPopupOffered(1, 1, "http://pay/");
  Run();
  ASSERT_EQ(people_heard_.back().name, "popup.offered");
  const std::string popup = people_heard_.back().data["popup"];
  Blindfold(false, kPerson);
  emitted_.clear();
  people_heard_.clear();
  // The person accepts it when agents may see again.
  ActAs(kPerson, "popup.accept", {{"popup", popup}});
  Engine().OnViewReady(2);
  Run();
  EXPECT_EQ(News(emitted_), std::vector<std::string>{"tab.opened"});
  EXPECT_EQ(News(people_heard_), (std::vector<std::string>{
                                     "tab.opened", "tab.address http://pay/"}));
  const Json for_agents = List(kAgent)["tabs"];
  EXPECT_EQ(for_agents.size(), 2u);
  for (const Json& tab : for_agents) {
    EXPECT_FALSE(tab.contains("url")) << tab;
  }
  emitted_.clear();
  const Json tabs = List(kPerson)["tabs"];
  EXPECT_EQ(tabs[0]["url"], "http://bank/");
  EXPECT_EQ(tabs[1]["url"], "http://pay/");
  for (const Event& event : emitted_) {
    EXPECT_EQ(ToText(event.data).find("http://"), std::string::npos)
        << event.name << " " << event.data;
  }
  // The next one is for all again.
  GoTo("Shop");
  EXPECT_EQ(List(kAgent)["tabs"][0]["url"], "http://a/");
}

TEST_F(ViewerNewsTest, ListsWhatALateViewerHasMissed) {
  OpenTab();
  GoTo("Shop");
  const auto tab = [this](const Caller& caller = kPerson) {
    return List(caller)["tabs"][0];
  };
  for (const char* name : {"cursor", "crashed", "load_error"}) {
    EXPECT_FALSE(tab().contains(name)) << name;
  }
  Engine().OnCursorChanged(1, "pointer");
  Engine().OnNavigationComplete(1, 0, 0, -102);
  EXPECT_EQ(tab()["cursor"], "pointer");
  EXPECT_EQ(tab()["load_error"], -102);
  EXPECT_FALSE(tab().contains("crashed"));
  Engine().OnNavigationComplete(1, 0, 0, kNavigationAborted);
  EXPECT_EQ(tab()["load_error"], -102) << "a download changes nothing";
  Engine().OnNavigationComplete(1, 0, 0, kNavigationCrashed);
  EXPECT_EQ(tab()["crashed"], true);
  for (const char* name : {"cursor", "crashed", "load_error"}) {
    EXPECT_FALSE(tab(kAgent).contains(name)) << name;
  }
  // Somebody asks for another page, and it is as if nothing had happened.
  const CallAnswer answer =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  EXPECT_FALSE(tab().contains("crashed"));
  EXPECT_FALSE(tab().contains("load_error"));
  Engine().OnNavigationComplete(1, 0, 0, -102);
  Load("Shop");
  EXPECT_FALSE(tab().contains("load_error")) << "it has loaded after all";
}

TEST_F(ViewerNewsTest, TellsOnlyPeopleOfTroubleUnderABlindfold) {
  OpenTab();
  GoTo("Shop");
  Blindfold(true, kPerson);
  Engine().OnCursorChanged(1, "help");
  Engine().OnNavigationComplete(1, 0, 0, -102);
  Run();
  Blindfold(false, kPerson);
  emitted_.clear();
  const Json tab = List(kPerson)["tabs"][0];
  EXPECT_EQ(tab["cursor"], "help");
  EXPECT_EQ(tab["load_error"], -102);
  // Plugins hear of the answer to a person as well.
  EXPECT_FALSE(emitted_.empty());
  for (const Event& event : emitted_) {
    EXPECT_EQ(ToText(event.data).find("load_error"), std::string::npos)
        << event.name;
  }
}

TEST_F(ViewerNewsTest, ListsOpenRequestsForHelp) {
  OpenTab();
  EXPECT_FALSE(List().contains("control"));
  Ask("help.ask",
      {{"session", session_}, {"reason", "Log in."}, {"seconds", 0}});
  EXPECT_EQ(List()["control"], Json({{"state", "waiting"},
                                     {"request", 1},
                                     {"reason", "Log in."},
                                     {"asked_by", "claude"}}));
  CallAs(kPerson, "control.take", {{"session", session_}});
  EXPECT_EQ(List()["control"]["state"], "taken");
  EXPECT_EQ(List()["control"]["holder"], "Ann");
  CallAs(kPerson, "control.give", {{"session", session_}});
  EXPECT_FALSE(List().contains("control"));
}

TEST(DescribeSessionsTest, NamesEveryState) {
  std::vector<SessionInfo> sessions(3);
  sessions[0].state = LifeState::kStarting;
  sessions[1].state = LifeState::kOpen;
  sessions[1].storage = StorageMode::kStateless;
  sessions[1].unused = std::chrono::seconds(61);
  sessions[2].state = LifeState::kClosing;
  const Sharing sharing(
      std::make_shared<SessionJournals>(std::make_shared<TaskQueue>()));
  const SessionAgents agents(std::make_shared<TaskQueue>(),
                             [](const std::string&) {});
  const Json list =
      DescribeSessions(sessions, sharing, agents, kAgent).value["sessions"];
  EXPECT_EQ(list[0]["state"], "starting");
  EXPECT_EQ(list[1]["state"], "open");
  EXPECT_EQ(list[1]["storage"], "stateless");
  EXPECT_EQ(list[1]["unused_seconds"], 61);
  EXPECT_EQ(list[2]["state"], "closing");
}

}  // namespace
}  // namespace t1000
