// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/session_commands.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "command_recorder.h"
#include "fake_engine.h"

namespace t1000 {
namespace {

// The commands on a real session manager with an engine the test plays.
class SessionCommandsTest : public CommandTest {
 protected:
  SessionCommandsTest() {
    RegisterSessionCommands(*registry_, manager_);
    ForwardSessionEvents(*manager_, events_);
    Run();
  }

  EngineSessionEvents& Engine(size_t session) {
    return *engine_->sessions.at(session)->events();
  }

  // The handle of a new open session.
  std::string OpenSession(const Json& parameters = Json::object()) {
    const CallAnswer answer = Call("session.open", parameters);
    ProtectionReached protection;
    protection.filesystem = "data-writes-denied";
    const size_t session = engine_->sessions.size() - 1;
    Engine(session).OnPrepared(protection, {});
    Engine(session).OnStateChanged("ACTIVE");
    Run();
    EXPECT_EQ(answer.code(), "");
    EXPECT_EQ(answer.value()["protection"]["filesystem"], "data-writes-denied");
    return answer.value()["session"];
  }

  // The handle of a new open tab in the first session.
  std::string OpenTab(const std::string& session) {
    const CallAnswer answer = Call("tab.open", {{"session", session}});
    Engine(0).OnViewReady(engine_->sessions[0]->views.back());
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

  const std::shared_ptr<FakeEngine> engine_ = std::make_shared<FakeEngine>();
  const std::shared_ptr<SessionManager> manager_ =
      std::make_shared<SessionManager>(core_, engine_);
};

TEST_F(SessionCommandsTest, OpensAPageAndClosesEverything) {
  const std::string session = OpenSession({{"name", "mine"}});
  const std::string tab = OpenTab(session);
  EXPECT_EQ(engine_->sessions[0]->calls,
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
  EXPECT_EQ(
      list[0]["tabs"],
      Json::array({{{"tab", tab}, {"state", "open"}, {"title", "A page"}}}));

  const CallAnswer closed_tab = Call("tab.close", {{"tab", tab}});
  Engine(0).OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(closed_tab.value(), Json({{"forced", false}}));
  const CallAnswer closed = Call("session.close", {{"session", session}});
  Engine(0).OnClosed("closed");
  Run();
  EXPECT_EQ(closed.value(), Json({{"forced", false}}));
  EXPECT_EQ(EventNames(), (std::vector<std::string>{"page.loaded", "tab.ended",
                                                    "session.ended"}));
  EXPECT_EQ(Call("session.close", {{"session", session}}).code(), "");
  EXPECT_EQ(Call("session.list").value()["sessions"], Json::array());
}

TEST_F(SessionCommandsTest, PassesTheOptionsOn) {
  Call("session.open", {{"storage", "stateless"}, {"allow_unprotected", true}});
  EXPECT_EQ(engine_->sessions[0]->options.storage, StorageMode::kStateless);
  EXPECT_TRUE(engine_->sessions[0]->options.allow_unprotected);
  const std::string session = OpenSession();
  EXPECT_EQ(engine_->sessions[1]->options.storage, StorageMode::kMemory);
  EXPECT_FALSE(engine_->sessions[1]->options.allow_unprotected);
  Call("tab.open", {{"session", session}, {"width", 300}, {"height", 200}});
  EXPECT_EQ(engine_->sessions[1]->calls.back(), "create 300x200");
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
  NavigationResult refused;
  refused.outcome = NavigationOutcome::kNetworkError;
  refused.status = -102;
  EXPECT_EQ(DescribeNavigation(refused).error->details,
            Json({{"status", -102}}));
}

TEST(DescribeSessionEventTest, SaysWhatHappenedAndWhy) {
  SessionEvent event;
  event.kind = SessionEvent::Kind::kTabCrashed;
  event.session = "s-1";
  event.tab = "t-1";
  EXPECT_EQ(DescribeSessionEvent(event).name, "tab.crashed");
  EXPECT_EQ(DescribeSessionEvent(event).data,
            Json({{"session", "s-1"}, {"tab", "t-1"}}));
  event.kind = SessionEvent::Kind::kTabEnded;
  event.engine_reason = "closed";
  EXPECT_EQ(DescribeSessionEvent(event).name, "tab.ended");
  EXPECT_EQ(DescribeSessionEvent(event).data,
            Json({{"session", "s-1"},
                  {"tab", "t-1"},
                  {"reason", "closed"},
                  {"engine_reason", "closed"}}));
  event.kind = SessionEvent::Kind::kSessionEnded;
  event.tab = "";
  const std::vector<std::pair<EndReason, std::string>> reasons = {
      {EndReason::kClosed, "closed"},
      {EndReason::kIdle, "idle"},
      {EndReason::kShutdown, "shutdown"},
      {EndReason::kFailed, "failed"},
  };
  for (const auto& [reason, name] : reasons) {
    event.reason = reason;
    const Event described = DescribeSessionEvent(event);
    EXPECT_EQ(described.name, "session.ended");
    EXPECT_EQ(described.data["reason"], name);
    EXPECT_FALSE(described.data.contains("tab"));
  }
}

TEST(DescribeSessionEventTest, TellsOfPopupsAndTheCursor) {
  SessionEvent event;
  event.session = "s-1";
  event.tab = "t-1";
  event.kind = SessionEvent::Kind::kCursorChanged;
  event.cursor = "pointer";
  EXPECT_EQ(DescribeSessionEvent(event).name, "tab.cursor");
  EXPECT_EQ(DescribeSessionEvent(event).data,
            Json({{"session", "s-1"}, {"tab", "t-1"}, {"cursor", "pointer"}}));
  event.popup = "p-1";
  event.url = "http://a/";
  event.kind = SessionEvent::Kind::kPopupOffered;
  EXPECT_EQ(DescribeSessionEvent(event).name, "popup.offered");
  EXPECT_EQ(DescribeSessionEvent(event).data, Json({{"session", "s-1"},
                                                    {"tab", "t-1"},
                                                    {"popup", "p-1"},
                                                    {"url", "http://a/"}}));
  event.kind = SessionEvent::Kind::kPopupEnded;
  EXPECT_EQ(DescribeSessionEvent(event).name, "popup.ended");
  EXPECT_EQ(DescribeSessionEvent(event).data,
            Json({{"session", "s-1"}, {"tab", "t-1"}, {"popup", "p-1"}}));
}

TEST(DescribeSessionEventTest, SaysHowALoadEnded) {
  SessionEvent event;
  event.kind = SessionEvent::Kind::kPageLoaded;
  event.session = "s-1";
  event.tab = "t-1";
  event.status = 404;
  EXPECT_EQ(DescribeSessionEvent(event).name, "page.loaded");
  EXPECT_EQ(DescribeSessionEvent(event).data,
            Json({{"session", "s-1"}, {"tab", "t-1"}, {"status", 404}}));
  event.status = -102;
  EXPECT_EQ(DescribeSessionEvent(event).name, "page.failed");
  EXPECT_EQ(DescribeSessionEvent(event).data,
            Json({{"session", "s-1"}, {"tab", "t-1"}, {"error", -102}}));
}

TEST(DescribeSessionsTest, NamesEveryState) {
  std::vector<SessionInfo> sessions(3);
  sessions[0].state = LifeState::kStarting;
  sessions[1].state = LifeState::kOpen;
  sessions[1].storage = StorageMode::kStateless;
  sessions[1].unused = std::chrono::seconds(61);
  sessions[2].state = LifeState::kClosing;
  const Json list = DescribeSessions(sessions).value["sessions"];
  EXPECT_EQ(list[0]["state"], "starting");
  EXPECT_EQ(list[1]["state"], "open");
  EXPECT_EQ(list[1]["storage"], "stateless");
  EXPECT_EQ(list[1]["unused_seconds"], 61);
  EXPECT_EQ(list[2]["state"], "closing");
}

}  // namespace
}  // namespace t1000
