// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/page_settled.h"

#include <optional>
#include <utility>

namespace t1000 {
namespace {

class Settling final : public std::enable_shared_from_this<Settling> {
 public:
  Settling(std::shared_ptr<TaskQueue> core,
           std::shared_ptr<SessionManager> manager,
           std::string tab,
           const PageSettleOptions& options,
           std::function<void()> done)
      : core_(std::move(core)),
        manager_(std::move(manager)),
        tab_(std::move(tab)),
        options_(options),
        done_(std::move(done)) {}
  Settling(const Settling&) = delete;
  Settling& operator=(const Settling&) = delete;

  void Start() {
    // The timers and the follower keep this alive until it is finished.
    limit_ = core_->PostDelayed(
        options_.limit, [self = shared_from_this()] { self->Finish(); });
    // The quiet time starts when the page is shown. Until then it may be about
    // to go away.
    follower_ = manager_->FollowPage(
        tab_,
        [self = shared_from_this()](const PageView& page) {
          self->Look(page.loading);
          return !self->done_;
        },
        [self = shared_from_this()](PageError) { self->Finish(); });
  }

 private:
  // The page has changed, or is shown for the first time.
  void Look(bool loading) {
    if (loading) {
      Stop(quiet_);
    } else {
      RestartQuiet();
    }
  }

  void RestartQuiet() {
    Stop(quiet_);
    if (done_) {
      quiet_ = core_->PostDelayed(
          options_.quiet, [self = shared_from_this()] { self->QuietPassed(); });
    }
  }

  // The follower does not hear when the page begins to go away, only when there
  // is something to show again. So if it is on its way, that starts a new quiet
  // time, unless the limit comes first.
  void QuietPassed() {
    quiet_.reset();
    manager_->HasLoadedPage(tab_, [self = shared_from_this()](bool loaded) {
      if (loaded && !self->quiet_) {
        self->Finish();
      }
    });
  }

  void Finish() {
    if (!done_) {
      return;
    }
    const auto done = std::exchange(done_, nullptr);
    Stop(quiet_);
    Stop(limit_);
    manager_->StopFollowing(tab_, follower_);
    done();
  }

  void Stop(std::optional<TaskQueue::TaskId>& timer) {
    if (const auto id = std::exchange(timer, std::nullopt)) {
      core_->Cancel(*id);
    }
  }

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<SessionManager> manager_;
  const std::string tab_;
  const PageSettleOptions options_;
  std::function<void()> done_;  // Null once done.
  PageFollowerId follower_ = 0;
  std::optional<TaskQueue::TaskId> quiet_;
  std::optional<TaskQueue::TaskId> limit_;
};

}  // namespace

void WhenPageSettled(std::shared_ptr<TaskQueue> core,
                     std::shared_ptr<SessionManager> manager,
                     const std::string& tab,
                     const PageSettleOptions& options,
                     std::function<void()> done) {
  std::make_shared<Settling>(std::move(core), std::move(manager), tab, options,
                             std::move(done))
      ->Start();
}

}  // namespace t1000
