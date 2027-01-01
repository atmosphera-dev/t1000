// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "feed/tab_feed.h"

#include <tuple>

namespace t1000 {
namespace {

bool IsOlder(const PictureInfo& a, const PictureInfo& b) {
  return std::tie(a.generation, a.sequence) <
         std::tie(b.generation, b.sequence);
}

bool Fulfills(const FeedPicture& picture, const PictureWish& wish) {
  return (wish.document == 0 ||
          picture.page->info().document == wish.document) &&
         !(wish.fresh && picture.stale);
}

}  // namespace

bool TabFeed::Listener::Give(const std::shared_ptr<const Sound>& sound) {
  std::unique_lock lock(mutex_);
  if (over_) {
    return false;
  }
  over_ = !sound;
  waiting_.push_back(sound);
  if (calling_) {
    return false;
  }
  calling_ = true;
  caller_ = std::this_thread::get_id();
  while (!waiting_.empty()) {
    const std::shared_ptr<const Sound> next = std::move(waiting_.front());
    waiting_.pop_front();
    lock.unlock();
    take_(next);
    lock.lock();
  }
  calling_ = false;
  idle_.notify_all();
  return stopped_;
}

bool TabFeed::Listener::Stop() {
  std::unique_lock lock(mutex_);
  over_ = stopped_ = true;
  waiting_.clear();
  idle_.wait(lock, [this] {
    return !calling_ || caller_ == std::this_thread::get_id();
  });
  return !calling_;
}

TabFeed::TabFeed(std::string tab)
    : pool_(std::make_shared<PicturePool>(std::move(tab))) {}

void TabFeed::WhenPicture(
    const PictureWish& wish,
    std::function<void(std::optional<FeedPicture>)> done) {
  std::optional<FeedPicture> latest;
  {
    std::lock_guard lock(mutex_);
    latest = Latest();
    if (pool_ && !(latest && Fulfills(*latest, wish))) {
      waiters_.emplace_back(wish, std::move(done));
      return;
    }
  }
  done(std::move(latest));
}

SubscriberId TabFeed::Subscribe(std::function<void()> notify) {
  std::lock_guard lock(mutex_);
  Subscriber& subscriber = subscribers_[++last_subscriber_];
  subscriber.notify = std::move(notify);
  subscriber.new_page = !!page_;
  subscriber.new_drop_down = !!drop_down_;
  return last_subscriber_;
}

void TabFeed::Unsubscribe(SubscriberId subscriber) {
  std::lock_guard lock(mutex_);
  subscribers_.erase(subscriber);
}

TabFeed::News TabFeed::Take(SubscriberId subscriber) {
  std::lock_guard lock(mutex_);
  News news;
  news.ended = !pool_;
  const auto found = subscribers_.find(subscriber);
  if (found == subscribers_.end()) {
    return news;
  }
  Subscriber& taker = found->second;
  news.dropped = taker.dropped;
  if (page_ && HasNews(taker)) {
    news.picture = Latest();
    taker.new_page = false;
    taker.new_drop_down = false;
    taker.list_closed = false;
  }
  return news;
}

SubscriberId TabFeed::Listen(SoundTaker take) {
  {
    std::lock_guard lock(mutex_);
    if (pool_) {
      listeners_[++last_subscriber_] =
          std::make_shared<Listener>(std::move(take));
      return last_subscriber_;
    }
  }
  take(nullptr);
  return 0;
}

void TabFeed::StopListening(SubscriberId listener) {
  std::shared_ptr<Listener> stopping;
  {
    std::lock_guard lock(mutex_);
    const auto found = listeners_.find(listener);
    if (found == listeners_.end()) {
      return;
    }
    stopping = found->second;
  }
  // Without the lock, as the call that this waits for may use the feed. Others
  // who stop it meanwhile must find it, to wait as well.
  if (stopping->Stop()) {
    Forget(listener);
  }
}

void TabFeed::Give(const Listeners& listeners,
                   const std::shared_ptr<const Sound>& sound) {
  for (const auto& [id, listener] : listeners) {
    if (listener->Give(sound)) {
      Forget(id);
    }
  }
}

void TabFeed::Forget(SubscriberId listener) {
  std::shared_ptr<Listener> last;  // Freed without the lock.
  std::lock_guard lock(mutex_);
  if (const auto found = listeners_.find(listener); found != listeners_.end()) {
    last = std::move(found->second);
    listeners_.erase(found);
  }
}

bool TabFeed::HasEnded() const {
  std::lock_guard lock(mutex_);
  return !pool_;
}

bool TabFeed::IsFollowed(std::optional<SubscriberId> besides) const {
  std::lock_guard lock(mutex_);
  const size_t others =
      subscribers_.size() - (besides ? subscribers_.count(*besides) : 0);
  return others > 0 || !listeners_.empty();
}

void TabFeed::End() {
  std::vector<std::function<void()>> notify;
  Listeners listeners;
  std::vector<Waiter> waiters;
  // Let go of these without the lock: that may free a lot of memory.
  std::shared_ptr<PicturePool> pool;
  std::shared_ptr<const Picture> page;
  std::shared_ptr<const Picture> drop_down;
  {
    std::lock_guard lock(mutex_);
    if (!pool_) {
      return;
    }
    pool.swap(pool_);
    page.swap(page_);
    drop_down.swap(drop_down_);
    waiters.swap(waiters_);
    listeners = listeners_;
    for (const auto& [id, subscriber] : subscribers_) {
      notify.push_back(subscriber.notify);
    }
  }
  for (const Waiter& waiter : waiters) {
    waiter.second(std::nullopt);
  }
  Give(listeners, nullptr);
  for (const std::function<void()>& call : notify) {
    call();
  }
}

void TabFeed::OnGeometry(uint64_t generation, const ViewSize&) {
  std::lock_guard lock(mutex_);
  generation_ = generation;
}

void TabFeed::OnDropDown(const std::optional<ViewRect>& bounds) {
  std::shared_ptr<const Picture> closed;
  Calls calls;
  {
    std::lock_guard lock(mutex_);
    drop_down_bounds_ = bounds;
    if (!bounds && drop_down_) {
      closed.swap(drop_down_);
      calls = AnnounceClosedList();
    }
  }
  for (const std::function<void()>& call : calls) {
    call();
  }
}

void TabFeed::OnPicture(const PictureInfo& info, const PixelReader& read) {
  TakeIn(info, [&](PicturePool& pool) { return pool.Copy(info, read); });
}

void TabFeed::OnCardPicture(const PictureInfo& info,
                            std::shared_ptr<CardPicture> card) {
  TakeIn(info,
         [&](PicturePool& pool) { return pool.Keep(info, std::move(card)); });
}

void TabFeed::TakeIn(const PictureInfo& info, const MakePicture& make) {
  std::shared_ptr<PicturePool> pool;
  {
    std::lock_guard lock(mutex_);
    pool = PoolFor(info);
  }
  std::shared_ptr<const Picture> picture = pool ? make(*pool) : nullptr;
  if (!picture) {
    return;
  }
  Calls calls;
  {
    std::lock_guard lock(mutex_);
    if (!Keep(picture)) {
      return;
    }
    calls = Announce(info.surface);
  }
  for (const std::function<void()>& call : calls) {
    call();
  }
}

void TabFeed::OnSound(const SoundInfo& info, const SampleReader& read) {
  Listeners listeners;
  {
    std::lock_guard lock(mutex_);
    listeners = listeners_;
  }
  if (listeners.empty() || info.rate <= 0 || info.channels <= 0 ||
      info.frames <= 0) {
    return;
  }
  const auto sound = std::make_shared<Sound>();
  sound->info = info;
  sound->samples.resize(static_cast<size_t>(info.channels) * info.frames);
  if (!read(sound->samples)) {
    return;
  }
  Give(listeners, sound);
}

bool TabFeed::WantsSound() const {
  std::lock_guard lock(mutex_);
  return !listeners_.empty();
}

// Null if nobody needs the picture: the tab has ended, the view has changed
// since, there is a newer one, or it is of a list that has closed or whose page
// we have not seen.
std::shared_ptr<PicturePool> TabFeed::PoolFor(const PictureInfo& info) const {
  const auto& kept = info.surface == Surface::kPage ? page_ : drop_down_;
  if (kept && IsOlder(info, kept->info())) {
    return nullptr;
  }
  if (info.generation < generation_ ||
      (info.surface == Surface::kDropDown && !(page_ && drop_down_bounds_))) {
    return nullptr;
  }
  return pool_;
}

std::optional<FeedPicture> TabFeed::Latest() const {
  if (!page_) {
    return std::nullopt;
  }
  FeedPicture latest;
  latest.page = page_;
  if (drop_down_ && drop_down_->info().generation >= page_->info().generation) {
    latest.drop_down = drop_down_;
  }
  latest.drop_down_bounds = drop_down_bounds_.value_or(ViewRect());
  latest.stale = page_->info().generation < generation_;
  return latest;
}

// Leaves the picture it replaces in |picture|, to be let go of without the
// lock. False if things have changed while the new one was copied.
bool TabFeed::Keep(std::shared_ptr<const Picture>& picture) {
  if (!PoolFor(picture->info())) {
    return false;
  }
  picture.swap(picture->info().surface == Surface::kPage ? page_ : drop_down_);
  return true;
}

bool TabFeed::HasNews(const Subscriber& subscriber) {
  return subscriber.new_page || subscriber.new_drop_down ||
         subscriber.list_closed;
}

// The page may not draw anything when that happens. Returns what has to be
// called.
TabFeed::Calls TabFeed::AnnounceClosedList() {
  Calls calls;
  for (auto& [id, subscriber] : subscribers_) {
    if (!HasNews(subscriber)) {
      calls.push_back(subscriber.notify);
    }
    subscriber.list_closed = true;
  }
  return calls;
}

// Marks the news for every subscriber. Returns what has to be called.
TabFeed::Calls TabFeed::Announce(Surface surface) {
  Calls calls;
  for (auto& [id, subscriber] : subscribers_) {
    if (!HasNews(subscriber)) {
      calls.push_back(subscriber.notify);
    }
    bool& is_new = surface == Surface::kPage ? subscriber.new_page
                                             : subscriber.new_drop_down;
    subscriber.dropped += is_new;
    is_new = true;
  }
  const std::optional<FeedPicture> latest = Latest();
  std::vector<Waiter> waiting;
  for (Waiter& waiter : waiters_) {
    if (latest && Fulfills(*latest, waiter.first)) {
      calls.push_back(
          [done = std::move(waiter.second), latest] { done(latest); });
    } else {
      waiting.push_back(std::move(waiter));
    }
  }
  waiters_ = std::move(waiting);
  return calls;
}

}  // namespace t1000
