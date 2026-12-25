// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_INTEGRATION_SESSION_FIXTURE_H_
#define T1000_TESTS_INTEGRATION_SESSION_FIXTURE_H_

#include <gtest/gtest.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "alloy/abi_check.h"
#include "core/task_queue.h"
#include "engine/alloy_engine.h"
#include "page_server.h"
#include "print_types.h"
#include "processes.h"
#include "renderer_crash.h"
#include "session/session_manager.h"

namespace t1000 {

// Only a stuck test waits this long.
inline constexpr std::chrono::seconds kPatience{90};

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

// Red, green, blue and alpha.
using Color = std::array<int, 4>;

inline Color ColorAt(const Picture& picture, int x, int y) {
  const uint8_t* const pixel =
      picture.pixels() + picture.info().stride * y + size_t{4} * x;
  return {pixel[2], pixel[1], pixel[0], pixel[3]};
}

// Follows a tab's pictures.
class Follower {
 public:
  explicit Follower(std::shared_ptr<TabFeed> feed)
      : feed_(std::move(feed)), subscriber_(feed_->Subscribe([this] {
          std::lock_guard lock(mutex_);
          news_ = true;
          changed_.notify_all();
        })) {}
  Follower(const Follower&) = delete;
  Follower& operator=(const Follower&) = delete;
  // The tab must have ended, or nothing may change in it any more.
  ~Follower() { feed_->Unsubscribe(subscriber_); }

  TabFeed::News Take() { return feed_->Take(subscriber_); }

  // The first picture that is new and |right|. An empty one, and a failed test,
  // if there is none in time or the tab ends.
  FeedPicture WaitFor(const std::function<bool(const FeedPicture&)>& right) {
    const auto deadline = std::chrono::steady_clock::now() + kPatience;
    while (true) {
      const TabFeed::News news = Take();
      if (news.picture && right(*news.picture)) {
        return *news.picture;
      }
      std::unique_lock lock(mutex_);
      if (news.ended || std::chrono::steady_clock::now() > deadline ||
          !changed_.wait_until(lock, deadline, [this] { return news_; })) {
        ADD_FAILURE() << "no such picture";
        return FeedPicture();
      }
      news_ = false;
    }
  }

 private:
  const std::shared_ptr<TabFeed> feed_;
  std::mutex mutex_;
  std::condition_variable changed_;
  bool news_ = false;  // Guarded by |mutex_|.
  const SubscriberId subscriber_;
};

// Whether this process has |count| files open again. The page server and Alloy
// close the last ones on threads of their own, which may still be at it when a
// session has ended.
inline bool OpenFilesReturnTo(size_t count) {
  const auto deadline = std::chrono::steady_clock::now() + kPatience;
  while (OpenFileCount() != count) {
    if (std::chrono::steady_clock::now() > deadline) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return true;
}

// Alloy, but tests also get at its sessions, for input.
class OpenEngine final : public Engine {
 public:
  explicit OpenEngine(std::shared_ptr<TaskQueue> core) : alloy_(core) {}

  std::shared_ptr<EngineSession> StartSession(
      const EngineSessionOptions& options,
      std::weak_ptr<EngineSessionEvents> events) override {
    auto session = alloy_.StartSession(options, std::move(events));
    latest_ = session;
    return session;
  }
  bool OffersWriteProtection() const override {
    return alloy_.OffersWriteProtection();
  }

  // The one started last, if it is still there. On the core thread.
  std::shared_ptr<EngineSession> latest() const { return latest_.lock(); }

 private:
  AlloyEngine alloy_;
  std::weak_ptr<EngineSession> latest_;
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
    engine_ = std::make_shared<OpenEngine>(core_->queue());
    manager_.emplace(core_->queue(), engine_, options);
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

  std::string OpenTab(const std::string& session,
                      const TabOptions& options = {}) {
    Pending<OpenTabResult> result;
    manager_->OpenTab(session, options, result.Function());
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

  std::shared_ptr<TabFeed> FeedOf(const std::string& tab) {
    Pending<std::shared_ptr<TabFeed>> feed;
    manager_->GetFeed(tab, feed.Function());
    return feed.Get();
  }

  PictureResult LatestPicture(const std::string& tab,
                              const PictureWish& wish = {}) {
    Pending<PictureResult> result;
    manager_->LatestPicture(tab, wish, result.Function());
    return result.Get();
  }

  // Moves the mouse to the middle of the first tab of the session started last,
  // and clicks if |click|. The tab must have loaded its page.
  void PointAtFirstTab(const std::string& tab, bool click) {
    const PictureResult now = LatestPicture(tab, {.fresh = true});
    ASSERT_FALSE(now.error);
    const PictureInfo& info = now.picture.page->info();
    PointerInput input;
    input.document = info.document;
    input.generation = info.generation;
    input.x = static_cast<int>(info.width / info.scale / 2);
    input.y = static_cast<int>(info.height / info.scale / 2);
    core_->queue()->Post([engine = engine_, input, click]() mutable {
      constexpr EngineViewId kFirstView = 1;
      const auto session = engine->latest();
      ASSERT_TRUE(session);
      EXPECT_NE(session->SendPointer(kFirstView, input), 0u);
      if (click) {
        input.action = PointerAction::kDown;
        EXPECT_NE(session->SendPointer(kFirstView, input), 0u);
        input.action = PointerAction::kUp;
        EXPECT_NE(session->SendPointer(kFirstView, input), 0u);
      }
    });
  }

  std::vector<SessionInfo> List() {
    Pending<std::vector<SessionInfo>> result;
    manager_->ListSessions(result.Function());
    return result.Get();
  }

  // False if the tab does not get this title in time. There is no event for it.
  bool WaitForTitle(const std::string& tab, const std::string& title) {
    const auto deadline = std::chrono::steady_clock::now() + kPatience;
    while (std::chrono::steady_clock::now() < deadline) {
      for (const SessionInfo& session : List()) {
        for (const TabInfo& info : session.tabs) {
          if (info.tab == tab && info.title == title) {
            return true;
          }
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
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
  std::shared_ptr<OpenEngine> engine_;
  std::optional<SessionManager> manager_;
};

}  // namespace t1000

#endif  // T1000_TESTS_INTEGRATION_SESSION_FIXTURE_H_
