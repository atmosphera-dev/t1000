// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/page_settled.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace t1000 {
namespace {

// A description that takes this much longer than others is behind.
constexpr TaskQueue::Duration kFarBehind = std::chrono::milliseconds(100);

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
    began_ = core_->Now();
    // The timers and the follower keep this alive until it is finished.
    limit_ = core_->PostDelayed(
        options_.limit, [self = shared_from_this()] { self->Finish(); });
    if (options_.action) {
      action_limit_ = core_->PostDelayed(options_.action_limit,
                                         [self = shared_from_this()] {
                                           self->action_limit_.reset();
                                           self->is_late_ = true;
                                           self->QuietPassed();
                                         });
    }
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
    Stop(quiet_);
    manager_->AskForActivity(
        tab_, options_.action ? options_.action->id() : 0,
        [self = shared_from_this()](const PageActivity& activity) {
          self->Judge(activity);
        });
  }

  void Judge(const PageActivity& page) {
    if (!page.is_loaded || !done_ || (quiet_ && !is_late_)) {
      return;
    }
    if (options_.action && !is_late_) {
      if (page.has_open_requests) {
        return;  // We are shown the page when they have ended.
      }
      const TaskQueue::Duration left = LeftOfLag(page);
      if (left > TaskQueue::Duration::zero()) {
        quiet_ = core_->PostDelayed(
            left, [self = shared_from_this()] { self->QuietPassed(); });
        return;
      }
    }
    Finish();
  }

  // How long a description may still take that has what came of the action, if
  // they are slow. It can have looked at the page a while before it was sent,
  // and the one after it takes as long again.
  TaskQueue::Duration LeftOfLag(const PageActivity& page) const {
    const TaskQueue::TimePoint reacted =
        std::max(began_, page.requests_ended) + options_.quiet;
    if (page.lag < kFarBehind || page.described >= reacted) {
      return TaskQueue::Duration::zero();
    }
    return reacted + 2 * page.lag - core_->Now();
  }

  void Finish() {
    if (!done_) {
      return;
    }
    const auto done = std::exchange(done_, nullptr);
    Stop(quiet_);
    Stop(limit_);
    Stop(action_limit_);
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
  std::optional<TaskQueue::TaskId> action_limit_;
  TaskQueue::TimePoint began_{};
  bool is_late_ = false;  // The time after an action is over.
};

}  // namespace

ActionWatch::ActionWatch(std::shared_ptr<SessionManager> manager,
                         std::string tab)
    : manager_(std::move(manager)),
      tab_(std::move(tab)),
      id_(manager_->WatchRequests(tab_)) {}

ActionWatch::~ActionWatch() {
  manager_->StopWatchingRequests(tab_, id_);
}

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
