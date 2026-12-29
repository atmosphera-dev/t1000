// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The session manager with real Alloy guests. Run one test at a time: they
// count the guest processes of this process.
#include <gtest/gtest.h>

#include <chrono>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <utility>

#include "notices.h"
#include "print_files.h"
#include "session_fixture.h"

namespace t1000 {
namespace {

const Caller kPerson{"Ann", CallerKind::kPerson};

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
  EXPECT_EQ(EventCount(), 1u) << "only that the first page has loaded";
  ExpectLoads(tab, "/page/after", "after");
}

// Collects the notices of a manager and hands out the files of its sessions.
class FilesClient {
 public:
  explicit FilesClient(SessionManager& manager) : manager_(manager) {
    manager_.AddNoticeObserver(
        [notices = notices_](const std::string&, const PageNotice& notice) {
          notices->Add(notice);
        });
  }

  Notices& notices() { return *notices_; }

  // What |use| returns for the session's files. A default value, and a failed
  // test, if there are none.
  template <typename Use>
  auto With(const std::string& session, const Use& use) {
    using Result = decltype(use(std::declval<SessionFiles&>()));
    Pending<Result> result;
    manager_.GetFiles(session, [use, done = result.Function()](
                                   const std::shared_ptr<SessionFiles>& files) {
      EXPECT_TRUE(files);
      done(files ? use(*files) : Result());
    });
    return result.Get();
  }

  // The whole file, read in chunks.
  std::string Read(const std::string& session, DownloadId download) {
    std::string content;
    while (true) {
      // Copies, in case that comes after a wait in vain.
      const DownloadChunk chunk = With(
          session, [download, offset = content.size()](SessionFiles& files) {
            return files.ReadDownload(kPerson, download, offset, 1'000'000);
          });
      EXPECT_FALSE(chunk.error);
      if (chunk.error || chunk.bytes.empty()) {
        return content;
      }
      content += chunk.bytes;
    }
  }

 private:
  SessionManager& manager_;
  const std::shared_ptr<Notices> notices_ = std::make_shared<Notices>();
};

TEST_F(SessionTest, KeepsDownloadsOfAnySize) {
  FilesClient client(*manager_);
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/page/start", "start");
  size_t count = 0;
  for (const size_t size : {size_t{0}, size_t{1}, size_t{5'000'000}}) {
    ++count;
    const std::string bytes = std::to_string(size);
    const auto result = GoTo(tab, "/download/" + bytes + "/report.pdf");
    EXPECT_TRUE(EndedAs(result, NavigationOutcome::kAborted));
    const PageNotice notice = client.notices().Wait("download.ended", count);
    EXPECT_EQ(notice.tab, tab);
    EXPECT_EQ(notice.details, (std::map<std::string, std::string>{
                                  {"download", std::to_string(count)},
                                  {"name", "report.pdf"},
                                  {"type", "application/pdf"},
                                  {"size", bytes},
                                  {"state", "complete"}}));
    EXPECT_TRUE(client.Read(session, count) == PageServer::FileContent(size));
  }
  const auto list = client.With(session, [](SessionFiles& files) {
    return files.ListDownloads(kPerson);
  });
  ASSERT_EQ(list.size(), 3u);
  EXPECT_EQ(list[2].offer.url, server_.Url("/download/5000000/report.pdf"));
  ExpectLoads(tab, "/page/after", "after");
}

TEST_F(SessionTest, KeepsAllDownloadsThatAPageStartsByItself) {
  FilesClient client(*manager_);
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  server_.SetPage("/several", R"html(<!doctype html><title>several</title>
<script>
for (const file of ['11/a.txt', '12/b.txt', '13/c.txt']) {
  const link = document.createElement('a');
  link.href = '/download/' + file;
  link.download = '';
  document.documentElement.append(link);
  link.click();
}
</script>)html");
  ExpectLoads(tab, "/several", "several");
  std::map<std::string, std::string> sizes;
  for (size_t count = 1; count <= 3; ++count) {
    PageNotice notice = client.notices().Wait("download.ended", count);
    EXPECT_EQ(notice.tab, tab);
    EXPECT_EQ(notice.details["state"], "complete");
    sizes[notice.details["name"]] = notice.details["size"];
  }
  EXPECT_EQ(sizes, (std::map<std::string, std::string>{
                       {"a.txt", "11"}, {"b.txt", "12"}, {"c.txt", "13"}}));
}

TEST_F(SessionTest, TakesADownloadInATabWithoutAPage) {
  FilesClient client(*manager_);
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  GoTo(OpenTab(session), "/download/10/a.txt");
  EXPECT_EQ(client.notices().Wait("download.ended").details["state"],
            "complete");
  EXPECT_EQ(client.Read(session, 1), PageServer::FileContent(10));
}

TEST_F(SessionTest, ADownloadOverTheLimitFailsAndLeavesRoomForOthers) {
  SessionManagerOptions options;
  options.download_limit = 1'000'000;
  Start(options);
  FilesClient client(*manager_);
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/page/start", "start");
  GoTo(tab, "/download/1000001/large.bin");
  EXPECT_EQ(client.notices().Wait("download.ended").details["reason"],
            "too-large");
  GoTo(tab, "/download/1000000/fits.bin");
  EXPECT_EQ(client.notices().Wait("download.ended", 2).details["state"],
            "complete");
  EXPECT_TRUE(client.Read(session, 2) == PageServer::FileContent(1'000'000));
}

TEST_F(SessionTest, ADownloadCanBeRemovedWhileItRuns) {
  SessionManagerOptions options;
  options.download_limit = 1'000'000;
  Start(options);
  FilesClient client(*manager_);
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/page/start", "start");
  GoTo(tab, "/slow/1000000/slow.bin");
  client.notices().Wait("download.started");
  EXPECT_TRUE(client.With(session, [](SessionFiles& files) {
    return files.RemoveDownload(kPerson, 1);
  }));
  EXPECT_EQ(client.notices().Wait("download.ended").details["reason"],
            "cancelled");
  server_.Release();
  GoTo(tab, "/download/1000000/other.bin");
  EXPECT_EQ(client.notices().Wait("download.ended", 2).details["state"],
            "complete");
  const auto list = client.With(session, [](SessionFiles& files) {
    return files.ListDownloads(kPerson);
  });
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].offer.name, "other.bin");
}

TEST_F(SessionTest, ADownloadThatIsCutOffFails) {
  FilesClient client(*manager_);
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/page/start", "start");
  GoTo(tab, "/cut-off/1000000/half.bin");
  PageNotice notice = client.notices().Wait("download.ended");
  EXPECT_EQ(notice.details["reason"], "interrupted");
  EXPECT_EQ(notice.details["size"], "0");
}

TEST_F(SessionTest, ADownloadEndsWithItsPage) {
  FilesClient client(*manager_);
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/page/start", "start");
  GoTo(tab, "/slow/1000000/slow.bin");
  client.notices().Wait("download.started");
  ExpectLoads(tab, "/page/next", "next");
  PageNotice notice = client.notices().Wait("download.ended");
  EXPECT_EQ(notice.details["reason"], "page-gone");

  GoTo(tab, "/slow/1000000/slow.bin");
  client.notices().Wait("download.started", 2);
  CloseTab(tab);
  notice = client.notices().Wait("download.ended", 2);
  EXPECT_EQ(notice.details["reason"], "page-gone");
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
  ExpectCrash(tab, held.Get());
  ExpectLoads(tab, "/page/after", "after");
  EXPECT_EQ(CountEvents(SessionEvent::Kind::kTabCrashed), 1u);
}

TEST_F(SessionTest, ATabWithoutARequestSurvivesTheEndOfItsRenderer) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/page/before", "before");
  for (const size_t crashes : {1, 2, 3}) {
    EXPECT_GT(KillRenderers(Children().at(0)), 0u);
    EXPECT_TRUE(WaitForEvents(SessionEvent::Kind::kTabCrashed, crashes));
    ExpectLoads(tab, "/page/after", "after");
  }
  EXPECT_EQ(CountEvents(SessionEvent::Kind::kTabCrashed), 3u);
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
  for (int round = 0; round < kRounds; ++round) {
    const std::string session = OpenSession();
    ASSERT_NE(session, "") << "round " << round;
    EXPECT_EQ(Children().size(), 1u);
    ExpectLoads(OpenTab(session), "/page/round", "round");
    EXPECT_FALSE(CloseSession(session).forced);
    EXPECT_TRUE(Children().empty()) << "round " << round;
  }
  EXPECT_TRUE(OpenFilesReturnTo(files))
      << "files before " << files << ", after " << OpenFileCount();
}

TEST_F(SessionTest, TellsTheCursorOverALink) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  const std::string tab = OpenTab(session);
  ExpectLoads(tab, "/link", "link");
  PointAtMiddle(tab, false);
  const SessionEvent event = WaitForEvent(SessionEvent::Kind::kCursorChanged);
  EXPECT_EQ(event.tab, tab);
  EXPECT_EQ(event.cursor, "pointer");
}

}  // namespace
}  // namespace t1000
