// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "feed/settled.h"

#include <utility>

namespace t1000 {
namespace {

// Lives on the core thread. The task for the limit owns it until it is done.
class Settling final : public std::enable_shared_from_this<Settling> {
 public:
  using Done = std::function<void(std::optional<FeedPicture>)>;

  Settling(std::shared_ptr<TaskQueue> core,
           std::shared_ptr<TabFeed> feed,
           const SettleOptions& options,
           Done done)
      : core_(std::move(core)),
        feed_(std::move(feed)),
        options_(options),
        done_(std::move(done)) {}
  Settling(const Settling&) = delete;
  Settling& operator=(const Settling&) = delete;

  void Start() {
    limit_ = core_->PostDelayed(
        options_.limit, [self = shared_from_this()] { self->Finish(); });
    subscriber_ = feed_->Subscribe([core = core_, weak = weak_from_this()] {
      core->Post([weak] {
        if (const auto alive = weak.lock()) {
          alive->Look();
        }
      });
    });
    Look();
  }

 private:
  // Something is new, so the page is still at it.
  void Look() {
    const TabFeed::News news = feed_->Take(subscriber_);
    if (news.ended) {
      Finish();
    } else if (news.picture) {
      Stop(quiet_);
      quiet_ = core_->PostDelayed(options_.quiet, [weak = weak_from_this()] {
        if (const auto alive = weak.lock()) {
          alive->QuietPassed();
        }
      });
    }
  }

  // If the picture is stale, a new one is on its way, and then we look again.
  void QuietPassed() {
    quiet_.reset();
    if (!IsStale()) {
      Finish();
    }
  }

  // There has been a picture, so this gets its answer at once.
  bool IsStale() const {
    bool stale = false;
    feed_->WhenPicture({}, [&stale](std::optional<FeedPicture> picture) {
      stale = picture && picture->stale;
    });
    return stale;
  }

  void Finish() {
    if (!done_) {
      return;
    }
    feed_->Unsubscribe(subscriber_);
    // The picture may have turned stale just now, or there is none yet.
    feed_->WhenPicture(
        {.fresh = true}, [core = core_, done = std::exchange(done_, nullptr)](
                             std::optional<FeedPicture> picture) {
          core->Post([done, picture = std::move(picture)] { done(picture); });
        });
    Stop(quiet_);
    // The last one, since this may be what keeps the object.
    Stop(limit_);
  }

  void Stop(std::optional<TaskQueue::TaskId>& timer) {
    if (const auto id = std::exchange(timer, std::nullopt)) {
      core_->Cancel(*id);
    }
  }

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<TabFeed> feed_;
  const SettleOptions options_;
  Done done_;  // Null once done.
  SubscriberId subscriber_ = 0;
  std::optional<TaskQueue::TaskId> quiet_;
  std::optional<TaskQueue::TaskId> limit_;
};

}  // namespace

void WhenSettled(std::shared_ptr<TaskQueue> core,
                 std::shared_ptr<TabFeed> feed,
                 const SettleOptions& options,
                 std::function<void(std::optional<FeedPicture>)> done) {
  std::make_shared<Settling>(std::move(core), std::move(feed), options,
                             std::move(done))
      ->Start();
}

}  // namespace t1000
