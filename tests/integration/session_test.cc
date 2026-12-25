// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The session manager with real Alloy guests. Run one test at a time: they
// count the guest processes of this process.
#include <gtest/gtest.h>

#include <chrono>
#include <iostream>
#include <string>

#include "session_fixture.h"

namespace t1000 {
namespace {

using std::chrono::seconds;

TEST_F(SessionTest, TwoSessionsWithTwoTabsEachLoadPages) {
  for (const std::string name : {"one", "two"}) {
    const std::string session = OpenSession();
    ASSERT_NE(session, "");
    const std::string first = OpenTab(session);
    const std::string second = OpenTab(session);
    ExpectLoads(first, "/page/" + name + "-first", name + "-first");
    ExpectLoads(second, "/page/" + name + "-second", name + "-second");
  }
  EXPECT_EQ(Children().size(), 2u);
}

TEST_F(SessionTest, ReportsAnHttpErrorAndANetworkError) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  const NavigationResult missing = GoTo(tab, "/missing");
  EXPECT_TRUE(EndedAs(missing, NavigationOutcome::kLoaded));
  EXPECT_EQ(missing.status, 404);
  Pending<NavigationResult> refused;
  manager_->GoToUrl(tab, "http://localhost:1/", refused.Function());
  const NavigationResult result = refused.Get();
  EXPECT_TRUE(EndedAs(result, NavigationOutcome::kNetworkError));
  EXPECT_LT(result.status, 0);
  Pending<NavigationResult> rejected;
  manager_->GoToUrl(tab, "http://", rejected.Function());
  EXPECT_TRUE(EndedAs(rejected.Get(), NavigationOutcome::kRejected));
}

TEST_F(SessionTest, AnEmptyAnswerIsAbortedAndLeavesTheTabUsable) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/page/before", "before");
  const NavigationResult empty = GoTo(tab, "/empty");
  EXPECT_TRUE(EndedAs(empty, NavigationOutcome::kAborted));
  EXPECT_EQ(empty.status, kNavigationAborted);
  EXPECT_EQ(EventCount(), 0u);
  ExpectLoads(tab, "/page/after", "after");
}

TEST_F(SessionTest, TabsOfOneSessionShareCookiesAndSessionsDoNot) {
  const std::string session = OpenSession();
  const std::string other = OpenSession();
  ASSERT_NE(session, "");
  ASSERT_NE(other, "");
  ExpectLoads(OpenTab(session), "/set-cookie", "set");
  ExpectLoads(OpenTab(session), "/cookie", "test=yes");
  ExpectLoads(OpenTab(other), "/cookie", "none");
}

TEST_F(SessionTest, ANewerRequestSupersedesTheOneBeforeIt) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  Pending<NavigationResult> held = StartGoingTo(tab, "/held");
  ASSERT_TRUE(server_.WaitForHeldRequest());
  ExpectLoads(tab, "/page/next", "next");
  EXPECT_TRUE(EndedAs(held.Get(), NavigationOutcome::kSuperseded));
}

TEST_F(SessionTest, ATabSurvivesTheEndOfItsRenderer) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/page/before", "before");
  Pending<NavigationResult> held = StartGoingTo(tab, "/held");
  ASSERT_TRUE(server_.WaitForHeldRequest());
  EXPECT_GT(KillRenderers(Children().at(0)), 0u);
  ExpectCrash(tab, held.Get(), /*may_load=*/false);
  ExpectLoads(tab, "/page/after", "after");
}

TEST_F(SessionTest, ATabWithoutARequestSurvivesTheEndOfItsRenderer) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/page/before", "before");
  EXPECT_GT(KillRenderers(Children().at(0)), 0u);
  ExpectCrash(tab, GoTo(tab, "/page/next"), /*may_load=*/true);
  ExpectLoads(tab, "/page/after", "after");
}

TEST_F(SessionTest, ASessionCrashLeavesTheOtherSessionAlone) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const pid_t process = Children().at(0);
  const std::string other = OpenSession();
  ASSERT_NE(other, "");
  const std::string tab = OpenTab(session);
  const std::string other_tab = OpenTab(other);
  Pending<NavigationResult> held = StartGoingTo(tab, "/held");
  ASSERT_TRUE(server_.WaitForHeldRequest());
  EXPECT_EQ(KillEngine(process), 1u);
  EXPECT_TRUE(EndedAs(held.Get(), NavigationOutcome::kCrashed));
  const SessionEvent event = WaitForEvent(SessionEvent::Kind::kSessionEnded);
  EXPECT_EQ(event.session, session);
  EXPECT_EQ(event.reason, EndReason::kFailed);
  EXPECT_EQ(event.engine_reason, "failed");
  EXPECT_EQ(EventCount(), 1u);
  EXPECT_TRUE(CloseSession(session).known);
  ExpectLoads(other_tab, "/page/still-here", "still-here");
}

TEST_F(SessionTest, ClosesATabAndKeepsItsSession) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  const std::string other = OpenTab(session);
  ExpectLoads(tab, "/page/a", "a");
  EXPECT_TRUE(CloseTab(tab).known);
  EXPECT_EQ(WaitForEvent(SessionEvent::Kind::kTabEnded).tab, tab);
  ExpectLoads(other, "/page/b", "b");
}

TEST_F(SessionTest, ForcesASessionWhosePageDoesNotUnload) {
  SessionManagerOptions options;
  // Chromium itself stops waiting for a page's handler after a second.
  options.close_limit = std::chrono::milliseconds(500);
  Start(options);
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  ExpectLoads(OpenTab(session), "/hang", "hang");
  const CloseResult result = CloseSession(session);
  EXPECT_TRUE(result.known);
  EXPECT_TRUE(result.forced);
  EXPECT_TRUE(Children().empty());
}

TEST_F(SessionTest, ForcesASessionWhoseEngineIsStuck) {
  SessionManagerOptions options;
  options.close_limit = seconds(2);
  Start(options);
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  EXPECT_EQ(StopEngine(Children().at(0)), 1u);
  const CloseResult result = CloseSession(session);
  EXPECT_TRUE(result.known);
  EXPECT_TRUE(result.forced);
  EXPECT_TRUE(Children().empty());
}

TEST_F(SessionTest, ShutsDownWithSessionsOpenAndOneStarting) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  ExpectLoads(OpenTab(session), "/page/open", "open");
  // Both calls come from one core task, so the new session cannot become ready
  // between them.
  Pending<OpenSessionResult> starting;
  Pending<bool> done;
  core_->queue()->Post([&] {
    manager_->OpenSession({}, starting.Function());
    manager_->Shutdown([done = done.Function()] { done(true); });
  });
  EXPECT_TRUE(done.Get());
  EXPECT_EQ(starting.Get().error, OpenSessionError::kClosed);
  EXPECT_TRUE(Children().empty());
}

TEST_F(SessionTest, LeavesNothingBehindAfterTwentyRounds) {
  constexpr int kRounds = 20;
  const size_t files = OpenFileCount();
  int known_failures = 0;
  for (int round = 0; round < kRounds; ++round) {
    const OpenSessionResult result = StartSession().Get();
    if (result.error) {
      std::cout << "round " << round << ": " << DescribeFailure(result)
                << std::endl;
      ASSERT_TRUE(IsKnownStartFailure(result));
      ++known_failures;
    } else {
      EXPECT_EQ(Children().size(), 1u);
      ExpectLoads(OpenTab(result.session), "/page/round", "round");
      EXPECT_FALSE(CloseSession(result.session).forced);
    }
    EXPECT_TRUE(Children().empty()) << "round " << round;
  }
  EXPECT_LE(known_failures, 1);
  EXPECT_TRUE(OpenFilesReturnTo(files))
      << "files before " << files << ", after " << OpenFileCount();
}

TEST_F(SessionTest, TellsTheCursorOverALink) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/link", "link");
  PointAtFirstTab(tab, false);
  const SessionEvent event = WaitForEvent(SessionEvent::Kind::kCursorChanged);
  EXPECT_EQ(event.tab, tab);
  EXPECT_EQ(event.cursor, "pointer");
}

}  // namespace
}  // namespace t1000
