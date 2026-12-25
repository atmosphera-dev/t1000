// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The session manager with real Alloy guests. Run one test at a time: they
// count the guest processes of this process.
#include <gtest/gtest.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "alloy/abi_check.h"
#include "core/task_queue.h"
#include "engine/alloy_engine.h"
#include "notices.h"
#include "page_server.h"
#include "print_files.h"
#include "print_types.h"
#include "processes.h"
#include "renderer_crash.h"
#include "session/session_manager.h"

namespace t1000 {
namespace {

using std::chrono::seconds;

// Only a stuck test waits this long.
constexpr seconds kPatience{90};

template <typename Result>
class Pending {
 public:
  auto Function() {
    return [promise = promise_](const Result& result) {
      promise->set_value(result);
    };
  }

  // The result. A default one, and a failed test, if there is none in time.
  Result Get() {
    if (future_.wait_for(kPatience) != std::future_status::ready) {
      ADD_FAILURE() << "no result";
      return Result();
    }
    return future_.get();
  }

 private:
  std::shared_ptr<std::promise<Result>> promise_ =
      std::make_shared<std::promise<Result>>();
  std::future<Result> future_ = promise_->get_future();
};

class SessionTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(CheckAlloyAbi().matches);
    ASSERT_TRUE(Children().empty());
    Start({});
  }

  void TearDown() override {
    ShutDown();
    // Alloy has reaped a session before it reports the end, so there is nothing
    // to wait for.
    for (const Process& left : Descendants(getpid())) {
      ADD_FAILURE() << "left running: " << left.id << " " << left.command;
    }
  }

  void Start(const SessionManagerOptions& options) {
    ShutDown();
    core_.emplace();
    manager_.emplace(core_->queue(),
                     std::make_shared<AlloyEngine>(core_->queue()), options);
    manager_->AddObserver([this](const SessionEvent& event) {
      std::lock_guard lock(mutex_);
      events_.push_back(event);
      changed_.notify_all();
    });
  }

  void ShutDown() {
    if (!manager_) {
      return;
    }
    Pending<bool> done;
    manager_->Shutdown([done = done.Function()] { done(true); });
    EXPECT_TRUE(done.Get());
    core_->Stop();
    manager_.reset();
    core_.reset();
  }

  Pending<OpenSessionResult> StartSession() {
    Pending<OpenSessionResult> result;
    manager_->OpenSession({}, result.Function());
    return result;
  }

  // The handle, or "" and a failed test that says why.
  std::string OpenSession() {
    const OpenSessionResult result = StartSession().Get();
    if (result.error) {
      ADD_FAILURE() << DescribeFailure(result);
      return "";
    }
    EXPECT_EQ(result.protection.filesystem, kWriteProtection);
    return result.session;
  }

  // See "Known problem" in docs/DEVELOPMENT.md.
  static bool IsKnownStartFailure(const OpenSessionResult& result) {
    return result.error == OpenSessionError::kFailed &&
           result.engine_reason == "failed" &&
           result.protection.filesystem.empty();
  }

  static std::string DescribeFailure(const OpenSessionResult& result) {
    return std::string(IsKnownStartFailure(result)
                           ? "KNOWN ALLOY START FAILURE"
                           : "the session did not start") +
           ": error " + testing::PrintToString(*result.error) +
           ", engine reason \"" + result.engine_reason + "\", protection \"" +
           result.protection.filesystem + "\"";
  }

  std::string OpenTab(const std::string& session) {
    Pending<OpenTabResult> result;
    manager_->OpenTab(session, {}, result.Function());
    const OpenTabResult tab = result.Get();
    EXPECT_FALSE(tab.error);
    return tab.tab;
  }

  Pending<NavigationResult> StartGoingTo(const std::string& tab,
                                         const std::string& path) {
    Pending<NavigationResult> result;
    manager_->GoToUrl(tab, server_.Url(path), result.Function());
    return result;
  }

  NavigationResult GoTo(const std::string& tab, const std::string& path) {
    return StartGoingTo(tab, path).Get();
  }

  void ExpectLoads(const std::string& tab,
                   const std::string& path,
                   const std::string& title) {
    const NavigationResult result = GoTo(tab, path);
    EXPECT_TRUE(EndedAs(result, NavigationOutcome::kLoaded)) << path;
    EXPECT_EQ(result.status, 200) << path;
    EXPECT_EQ(result.title, title) << path;
    EXPECT_NE(result.document, 0u) << path;
  }

  // |result| is that of a request in |tab| that met the end of the renderer.
  void ExpectCrash(const std::string& tab,
                   const NavigationResult& result,
                   bool may_load) {
    std::cout << "at the crash: " << testing::PrintToString(result)
              << std::endl;
    EXPECT_TRUE(EndedAsOneOf(
        result, OutcomesAtRendererCrash(CheckAlloyAbi().actual, may_load)));
    if (result.outcome == NavigationOutcome::kCrashed) {
      EXPECT_EQ(WaitForEvent(SessionEvent::Kind::kTabCrashed).tab, tab);
    }
  }

  CloseResult CloseSession(const std::string& session) {
    Pending<CloseResult> result;
    manager_->CloseSession(session, result.Function());
    return result.Get();
  }

  CloseResult CloseTab(const std::string& tab) {
    Pending<CloseResult> result;
    manager_->CloseTab(tab, result.Function());
    return result.Get();
  }

  // The first event of this kind. A default one, and a failed test, if there is
  // none in time.
  SessionEvent WaitForEvent(SessionEvent::Kind kind) {
    std::unique_lock lock(mutex_);
    SessionEvent found;
    const bool seen = changed_.wait_for(lock, kPatience, [&] {
      for (const SessionEvent& event : events_) {
        if (event.kind == kind) {
          found = event;
          return true;
        }
      }
      return false;
    });
    EXPECT_TRUE(seen) << "no event";
    return found;
  }

  size_t EventCount() {
    std::lock_guard lock(mutex_);
    return events_.size();
  }

  PageServer server_;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::vector<SessionEvent> events_;  // Guarded by |mutex_|.
  std::optional<CoreThread> core_;
  std::optional<SessionManager> manager_;
};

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
      const DownloadChunk chunk = With(session, [&](SessionFiles& files) {
        return files.ReadDownload(download, content.size(), 1'000'000);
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
  const auto list = client.With(
      session, [](SessionFiles& files) { return files.ListDownloads(); });
  ASSERT_EQ(list.size(), 3u);
  EXPECT_EQ(list[2].offer.url, server_.Url("/download/5000000/report.pdf"));
  ExpectLoads(tab, "/page/after", "after");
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
  EXPECT_TRUE(client.With(
      session, [](SessionFiles& files) { return files.RemoveDownload(1); }));
  EXPECT_EQ(client.notices().Wait("download.ended").details["reason"],
            "cancelled");
  server_.Release();
  GoTo(tab, "/download/1000000/other.bin");
  EXPECT_EQ(client.notices().Wait("download.ended", 2).details["state"],
            "complete");
  const auto list = client.With(
      session, [](SessionFiles& files) { return files.ListDownloads(); });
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
  std::cout << "files before " << files << ", after " << OpenFileCount()
            << std::endl;
  EXPECT_EQ(OpenFileCount(), files);
}

}  // namespace
}  // namespace t1000
