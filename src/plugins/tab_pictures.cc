// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/tab_pictures.h"

#include <algorithm>
#include <chrono>
#include <limits>
#include <utility>

namespace t1000 {
namespace {

// Until the engine has compared the clocks, which takes some milliseconds.
constexpr TaskQueue::Duration kRetry = std::chrono::milliseconds(50);

int64_t ToMicroseconds(TaskQueue::TimePoint time) {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             time.time_since_epoch())
      .count();
}

std::optional<int64_t> MachineTime(const Picture& picture,
                                   uint64_t PictureInfo::* time) {
  const PictureInfo& info = picture.info();
  return info.clock ? info.clock->ToMachineTime(info.*time) : std::nullopt;
}

}  // namespace

std::shared_ptr<PictureSource> MakePictureSource(SessionServices services) {
  auto source = std::make_shared<PictureSource>(services);
  services.core->Post(
      [sharing = services.sharing, weak = std::weak_ptr(source)] {
        sharing->ObserveBlindfolds([weak](const std::string& session, bool on) {
          if (const auto alive = weak.lock()) {
            alive->BlindfoldChanged(session, on);
          }
        });
      });
  return source;
}

PictureSource::PictureSource(SessionServices services)
    : services_(std::move(services)) {}

void PictureSource::BlindfoldChanged(const std::string& session, bool on) {
  hidden_until_us_[session] = on ? std::numeric_limits<int64_t>::max()
                                 : ToMicroseconds(services_.core->Now());
  std::erase_if(followers_, [](const auto& each) { return each.expired(); });
  const auto followers = followers_;
  for (const auto& each : followers) {
    const auto follower = each.lock();
    if (follower && follower->session_ == session) {
      follower->BlindfoldChanged(on);
    }
  }
}

std::optional<bool> PictureSource::IsAllowed(
    const std::string& session,
    std::optional<int64_t> time_us) const {
  const auto hidden = hidden_until_us_.find(session);
  if (hidden == hidden_until_us_.end()) {
    return true;
  }
  return time_us ? std::optional(*time_us > hidden->second) : std::nullopt;
}

PictureFollower::PictureFollower(
    std::shared_ptr<PictureSource> source,
    std::string tab,
    std::function<void(const PictureNotice&)> notify)
    : source_(std::move(source)),
      tab_(std::move(tab)),
      notify_(std::move(notify)) {}

std::optional<TimedPicture> PictureFollower::Take() {
  std::lock_guard lock(mutex_);
  return std::exchange(untaken_, std::nullopt);
}

void PictureFollower::Start() {
  if (ended_) {
    return;
  }
  source_->followers_.push_back(weak_from_this());
  const SessionServices& services = source_->services_;
  session_ = services.manager->SessionOf(tab_);
  services.manager->GetFeed(
      tab_, [self = shared_from_this()](const std::shared_ptr<TabFeed>& feed) {
        self->GotFeed(feed);
      });
}

void PictureFollower::GotFeed(const std::shared_ptr<TabFeed>& feed) {
  if (ended_) {
    return;
  }
  if (!feed) {
    return End();
  }
  feed_ = feed;
  source_->services_.manager->StartClock(tab_);
  subscriber_ = feed_->Subscribe(
      [core = source_->services_.core, weak = weak_from_this()] {
        core->Post([weak] {
          if (const auto alive = weak.lock()) {
            alive->Look();
          }
        });
      });
  if (source_->services_.sharing->HasBlindfold(session_)) {
    Tell(PictureNotice::Kind::kHidden, Now(), 0, 0);
  }
  Look();
}

void PictureFollower::End() {
  if (std::exchange(ended_, true)) {
    return;
  }
  std::erase_if(source_->followers_, [this](const auto& each) {
    const auto follower = each.lock();
    return !follower || follower.get() == this;
  });
  if (feed_) {
    feed_->Unsubscribe(subscriber_);
    feed_ = nullptr;
  }
  newest_.reset();
  if (retry_) {
    source_->services_.core->Cancel(*retry_);
  }
  // One that nobody has taken stays: it was given before the end.
  Tell(PictureNotice::Kind::kEnded, Now(), 0, 0);
}

void PictureFollower::Look() {
  if (!feed_) {
    return;
  }
  TabFeed::News news = feed_->Take(subscriber_);
  if (news.picture) {
    newest_ = std::move(news.picture);
    Offer();
  }
  if (news.ended) {
    End();
  }
}

void PictureFollower::Offer() {
  if (!newest_) {
    return;
  }
  if (source_->services_.sharing->HasBlindfold(session_)) {
    newest_.reset();
    return;
  }
  const std::optional<bool> allowed = IsAllowed(*newest_);
  if (!allowed) {
    return OfferLater();
  }
  if (*allowed) {
    return Give(*std::exchange(newest_, std::nullopt));
  }
  // A page that does not change draws nothing by itself, so without this there
  // would be no picture any more.
  newest_.reset();
  source_->services_.manager->DrawAgain(tab_);
}

void PictureFollower::OfferLater() {
  if (retry_) {
    return;
  }
  retry_ =
      source_->services_.core->PostDelayed(kRetry, [weak = weak_from_this()] {
        if (const auto alive = weak.lock()) {
          alive->retry_.reset();
          alive->source_->services_.manager->StartClock(alive->tab_);
          alive->Offer();
        }
      });
}

std::optional<bool> PictureFollower::IsAllowed(
    const FeedPicture& picture) const {
  for (const auto& part : {picture.page, picture.drop_down}) {
    const std::optional<bool> allowed =
        part ? source_->IsAllowed(
                   session_, MachineTime(*part, &PictureInfo::begin_time_us))
             : true;
    if (allowed != true) {
      return allowed;
    }
  }
  return true;
}

int64_t PictureFollower::TimeOf(const FeedPicture& picture) const {
  std::optional<int64_t> time =
      MachineTime(*picture.page, &PictureInfo::capture_time_us);
  if (picture.drop_down) {
    time = std::max(
        time, MachineTime(*picture.drop_down, &PictureInfo::capture_time_us));
  }
  // Both parts may be old: a list has closed. And without a clock, now is the
  // best there is.
  return time && *time > last_us_ ? *time : Now();
}

void PictureFollower::Give(FeedPicture picture) {
  const PictureInfo& info = picture.page->info();
  last_us_ = TimeOf(picture);
  // Freed without the lock.
  std::optional<TimedPicture> replaced = TimedPicture{picture, last_us_};
  {
    // Before any notice: whoever hears of another size must not get a picture
    // of the old one.
    std::lock_guard lock(mutex_);
    replaced.swap(untaken_);
  }
  if (info.width != width_ || info.height != height_) {
    width_ = info.width;
    height_ = info.height;
    Tell(PictureNotice::Kind::kResized, last_us_, width_, height_);
  }
  if (!replaced) {
    Tell(PictureNotice::Kind::kPicture, last_us_, width_, height_);
  }
}

void PictureFollower::BlindfoldChanged(bool on) {
  if (!feed_) {
    return;
  }
  Tell(on ? PictureNotice::Kind::kHidden : PictureNotice::Kind::kShown, Now(),
       0, 0);
  if (on) {
    newest_.reset();
    Take();
  } else {
    source_->services_.manager->DrawAgain(tab_);
  }
}

void PictureFollower::Tell(PictureNotice::Kind kind,
                           int64_t time_us,
                           int width,
                           int height) {
  notify_({kind, time_us, width, height});
}

int64_t PictureFollower::Now() const {
  return ToMicroseconds(source_->services_.core->Now());
}

}  // namespace t1000
