// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The manager with real threads: several callers, the core thread, and an
// engine whose events start on a thread of its own, as Alloy's do. Mostly for
// the thread sanitizer.
#include <gtest/gtest.h>

#include <atomic>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "core/task_queue.h"
#include "print_types.h"
#include "session/session_manager.h"

namespace t1000 {
namespace {

// Everything works at once.
class QuickSession final : public EngineSession {
 public:
  QuickSession(std::shared_ptr<TaskQueue> core,
               std::shared_ptr<TaskQueue> own_thread,
               std::weak_ptr<EngineSessionEvents> events)
      : core_(std::move(core)),
        own_thread_(std::move(own_thread)),
        events_(std::move(events)) {
    Send([](auto& receiver) { receiver.OnPrepared({}, {}); });
  }

  bool Accept() override {
    Send([](auto& receiver) { receiver.OnStateChanged("ACTIVE"); });
    return true;
  }
  bool CreateView(EngineViewId view,
                  const ViewSize&,
                  std::shared_ptr<EngineViewStream> stream) override {
    streams_[view] = std::move(stream);
    Send([view](auto& receiver) { receiver.OnViewReady(view); });
    return true;
  }
  uint64_t Navigate(EngineViewId view, const std::string&) override {
    const uint64_t request = ++requests_;
    own_thread_->Post([request, stream = streams_.at(view)] {
      PictureInfo info;
      info.document = request;
      info.width = 1;
      info.height = 1;
      info.stride = 4;
      stream->OnPicture(info, [](uint8_t*, size_t) { return true; });
    });
    Send([view, request](auto& receiver) {
      receiver.OnTitleChanged(view, request, "Title");
      receiver.OnNavigationComplete(view, request, request, 200);
    });
    return request;
  }
  void ResizeView(EngineViewId view, const ViewSize& size) override {
    Send([view, size](auto& receiver) { receiver.OnViewResized(view, size); });
  }
  bool AcceptPopup(EnginePopupId,
                   EngineViewId,
                   const ViewSize&,
                   std::shared_ptr<EngineViewStream>) override {
    return false;
  }
  void RefusePopup(EnginePopupId) override {}
  void CloseView(EngineViewId view) override {
    Send([view](auto& receiver) { receiver.OnViewClosed(view, "closed"); });
  }
  void Close() override {
    Send([](auto& receiver) { receiver.OnClosed("closed"); });
  }
  void Terminate() override {}
  void HandlePageRequests(std::weak_ptr<PageRequests>) override {}
  uint64_t SendInput(EngineViewId,
                     const std::string&,
                     uint64_t,
                     uint64_t,
                     const Input&) override {
    return 0;
  }
  bool AnswerDialog(EngineViewId, uint64_t, bool, const std::string&) override {
    return false;
  }
  void AnnounceClipboardChange() override {}
  uint64_t GoBack(EngineViewId) override { return 0; }
  uint64_t GoForward(EngineViewId) override { return 0; }
  uint64_t Reload(EngineViewId, bool) override { return 0; }
  void Stop(EngineViewId) override {}
  void OpenTools(EngineViewId,
                 std::shared_ptr<EngineToolsReceiver> receiver) override {
    receiver->OnToolsClosed();
  }
  bool SendToTools(EngineViewId, const std::string&) override { return false; }
  void CloseTools(EngineViewId) override {}
  void RequestPage(EngineViewId) override {}
  bool CanPausePages() const override { return true; }
  void PausePage(EngineViewId) override {}
  void ResumePage(EngineViewId) override {}
  void DescribeAgain(EngineViewId) override {}
  void CatchUp(EngineViewId, uint64_t) override {}
  void StartClock(EngineViewId) override {}
  void StartSound(EngineViewId) override {}

 private:
  void Send(std::function<void(EngineSessionEvents&)> event) {
    own_thread_->Post([core = core_, events = events_, event] {
      core->Post([events, event] {
        if (const auto receiver = events.lock()) {
          event(*receiver);
        }
      });
    });
  }

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<TaskQueue> own_thread_;
  const std::weak_ptr<EngineSessionEvents> events_;
  uint64_t requests_ = 0;
  std::map<EngineViewId, std::shared_ptr<EngineViewStream>> streams_;
};

class QuickEngine final : public Engine {
 public:
  explicit QuickEngine(std::shared_ptr<TaskQueue> core)
      : core_(std::move(core)) {}
  std::shared_ptr<EngineSession> StartSession(
      const EngineSessionOptions&,
      std::weak_ptr<EngineSessionEvents> events) override {
    return std::make_shared<QuickSession>(core_, own_thread_.queue(),
                                          std::move(events));
  }
  bool OffersWriteProtection() const override { return true; }

 private:
  const std::shared_ptr<TaskQueue> core_;
  CoreThread own_thread_;
};

// Calls |method| with |arguments| and waits for the result.
template <typename Result, typename... Parameters, typename... Arguments>
Result Wait(SessionManager& manager,
            void (SessionManager::*method)(Parameters...),
            const Arguments&... arguments) {
  std::promise<Result> result;
  (manager.*method)(arguments..., [&result](const Result& value) {
    result.set_value(value);
  });
  return result.get_future().get();
}

void ShutDown(SessionManager& manager) {
  std::promise<void> done;
  manager.Shutdown([&done] { done.set_value(); });
  done.get_future().wait();
}

TEST(SessionManagerThreadsTest, ServesSeveralCallersAtOnce) {
  constexpr int kCallers = 4;
  constexpr int kRounds = 25;
  CoreThread core;
  SessionManager manager(core.queue(),
                         std::make_shared<QuickEngine>(core.queue()));
  int ended = 0;  // Only the core thread counts, so there is no lock.
  manager.AddObserver([&ended](const SessionEvent& event) {
    ended += event.kind == SessionEvent::Kind::kSessionEnded;
  });
  std::vector<std::thread> callers;
  for (int caller = 0; caller < kCallers; ++caller) {
    callers.emplace_back([&manager] {
      for (int round = 0; round < kRounds; ++round) {
        const auto session = Wait<OpenSessionResult>(
            manager, &SessionManager::OpenSession, SessionOptions());
        EXPECT_FALSE(session.error);
        const auto tab = Wait<OpenTabResult>(manager, &SessionManager::OpenTab,
                                             session.session, TabOptions());
        EXPECT_FALSE(tab.error);
        const auto page = Wait<NavigationResult>(
            manager, &SessionManager::GoToUrl, tab.tab, "http://a/");
        EXPECT_TRUE(EndedAs(page, NavigationOutcome::kLoaded));
        EXPECT_EQ(page.title, "Title");
        PictureWish wish;
        wish.document = page.document;
        const auto picture = Wait<PictureResult>(
            manager, &SessionManager::LatestPicture, tab.tab, wish);
        EXPECT_FALSE(picture.error);
        EXPECT_FALSE(Wait<ResizeTabResult>(manager, &SessionManager::ResizeTab,
                                           tab.tab, ViewSize{640, 480})
                         .error);
        manager.Touch(tab.tab);
        Wait<std::vector<SessionInfo>>(manager, &SessionManager::ListSessions);
        EXPECT_TRUE(Wait<CloseResult>(manager, &SessionManager::CloseSession,
                                      session.session)
                        .known);
      }
    });
  }
  for (std::thread& caller : callers) {
    caller.join();
  }
  ShutDown(manager);
  core.Stop();
  EXPECT_EQ(ended, kCallers * kRounds);
}

TEST(SessionManagerThreadsTest, CompletesEveryCallWhenShutDownMeanwhile) {
  constexpr int kCallers = 4;
  constexpr int kSessions = 50;
  std::atomic<int> completed = 0;
  {
    CoreThread core;
    SessionManager manager(core.queue(),
                           std::make_shared<QuickEngine>(core.queue()));
    std::vector<std::thread> callers;
    for (int caller = 0; caller < kCallers; ++caller) {
      callers.emplace_back([&] {
        for (int i = 0; i < kSessions; ++i) {
          manager.OpenSession(
              {}, [&completed](const OpenSessionResult&) { ++completed; });
        }
      });
    }
    ShutDown(manager);
    for (std::thread& caller : callers) {
      caller.join();
    }
    core.Stop();
  }
  EXPECT_EQ(completed, kCallers * kSessions);
}

TEST(SessionManagerThreadsTest, MayBeDestroyedWithSessionsOpen) {
  CoreThread core;
  {
    SessionManager manager(core.queue(),
                           std::make_shared<QuickEngine>(core.queue()));
    Wait<OpenSessionResult>(manager, &SessionManager::OpenSession,
                            SessionOptions());
  }
  core.Stop();
}

}  // namespace
}  // namespace t1000
