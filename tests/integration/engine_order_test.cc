// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What AlloyEngine promises in engine/engine.h, where the session manager alone
// would hide a mistake.
#include "engine/alloy_engine.h"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "alloy/abi_check.h"
#include "core/task_queue.h"
#include "engine/engine.h"
#include "page_server.h"

namespace t1000 {
namespace {

// Only a stuck test waits this long.
constexpr std::chrono::seconds kPatience{90};

// Opens |views| views in a session, asks each of them to go to |url| from the
// moment it was asked for, and closes it as soon as it has told of its page.
// Used on the core thread only, but for WaitForEnd().
class ImpatientCaller final
    : public EngineSessionEvents,
      public std::enable_shared_from_this<ImpatientCaller> {
 public:
  ImpatientCaller(std::shared_ptr<TaskQueue> core,
                  EngineViewId views,
                  std::string url)
      : core_(std::move(core)), views_(views), url_(std::move(url)) {}

  bool Start(Engine& engine) {
    session_ = engine.StartSession({}, weak_from_this());
    return !!session_;
  }

  // False if it takes too long. The reason is in |end_reason|.
  bool WaitForEnd() {
    std::unique_lock lock(mutex_);
    return changed_.wait_for(lock, kPatience, [this] { return ended_; });
  }

  // To read after the end:
  std::string end_reason;
  size_t closed = 0;
  size_t early_requests = 0;    // Taken before the view was ready.
  size_t events_after_end = 0;  // Of a view that had been closed.

 private:
  void OnPrepared(const ProtectionReached&,
                  const std::vector<std::string>&) override {
    session_->Accept();
  }

  void OnStateChanged(const std::string& state) override {
    if (state == kEngineStateActive) {
      for (EngineViewId view = 1; view <= views_; ++view) {
        session_->CreateView(view, {800, 600}, nullptr);
        KeepAsking(view);
      }
    }
  }

  void OnClosed(const std::string& reason) override {
    session_ = nullptr;
    std::lock_guard lock(mutex_);
    end_reason = reason;
    ended_ = true;
    changed_.notify_all();
  }

  void OnViewReady(EngineViewId view) override {
    Note(view);
    ready_.insert(view);
    session_->Navigate(view, url_);
  }

  void OnViewClosed(EngineViewId view, const std::string&) override {
    closed_.insert(view);
    if (++closed == views_) {
      // Whatever comes too late is in the queue behind this by now.
      core_->PostDelayed(std::chrono::milliseconds(200),
                         [self = shared_from_this()] {
                           if (self->session_) {
                             self->session_->Close();
                           }
                         });
    }
  }

  void OnTitleChanged(EngineViewId view,
                      uint64_t,
                      const std::string&) override {
    Note(view);
  }

  void OnNavigationComplete(EngineViewId view,
                            uint64_t,
                            uint64_t,
                            int) override {
    Note(view);
  }

  void OnPageUpdate(EngineViewId view, PageUpdate update) override {
    Note(view);
    if (update.document != 0 && !update.frames.empty()) {
      session_->CloseView(view);
    }
  }

  void OnPageUpdateLost(EngineViewId view) override { Note(view); }

  void Note(EngineViewId view) { events_after_end += closed_.contains(view); }

  void KeepAsking(EngineViewId view) {
    if (ready_.contains(view) || !session_) {
      return;
    }
    early_requests += session_->Navigate(view, url_) != 0;
    core_->PostDelayed(
        std::chrono::microseconds(200),
        [self = shared_from_this(), view] { self->KeepAsking(view); });
  }

  const std::shared_ptr<TaskQueue> core_;
  const EngineViewId views_;
  const std::string url_;
  std::shared_ptr<EngineSession> session_;
  std::set<EngineViewId> ready_;
  std::set<EngineViewId> closed_;
  std::mutex mutex_;
  std::condition_variable changed_;
  bool ended_ = false;
};

TEST(AlloyEngineTest,
     AViewTakesNoRequestBeforeItIsReadyAndIsSilentAfterItsEnd) {
  ASSERT_TRUE(CheckAlloyAbi().matches);
  PageServer server;
  // A page that never stops changing, so that updates are always on their way.
  server.SetPage("/busy", R"(<!doctype html><title>Busy</title><p>0</p>
<script>setInterval(() => {
  document.querySelector('p').textContent = performance.now(); }, 1);
</script>)");
  constexpr EngineViewId kViews = 12;
  CoreThread core;
  AlloyEngine engine(core.queue());
  const auto caller = std::make_shared<ImpatientCaller>(core.queue(), kViews,
                                                        server.Url("/busy"));
  core.queue()->Post([&] { EXPECT_TRUE(caller->Start(engine)); });
  const bool ended = caller->WaitForEnd();
  core.Stop();
  ASSERT_TRUE(ended) << caller->closed << " of " << kViews << " views closed, "
                     << caller->early_requests << " early requests taken";
  // See "Known problem" in docs/DEVELOPMENT.md for "failed" without any view.
  EXPECT_EQ(caller->end_reason, "closed");
  EXPECT_EQ(caller->closed, kViews);
  EXPECT_EQ(caller->early_requests, 0u);
  EXPECT_EQ(caller->events_after_end, 0u);
}

}  // namespace
}  // namespace t1000
