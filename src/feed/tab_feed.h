// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_FEED_TAB_FEED_H_
#define T1000_FEED_TAB_FEED_H_

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "engine/engine.h"
#include "feed/picture.h"
#include "feed/sound.h"

namespace t1000 {

// What a tab shows.
struct FeedPicture {
  std::shared_ptr<const Picture> page;
  // The open drop-down list and where it is on the page. Null if none is open,
  // or it has not been drawn yet since the view changed.
  std::shared_ptr<const Picture> drop_down;
  ViewRect drop_down_bounds;
  // The view has changed since the page's picture was made: it got another
  // size, went to another page, opened a list, or its page crashed. Except
  // after a crash, a new picture is on its way.
  bool stale = false;
};

struct PictureWish {
  uint64_t document = 0;  // Only a picture of this one. 0: of any.
  bool fresh = false;     // Not a stale one.
};

using SubscriberId = uint64_t;

// Keeps the latest picture of one tab and tells subscribers about new ones. A
// page that does not change makes no pictures, so the one kept here is the
// answer, however old it is.
//
// Every method may be called on any thread. No function given to it runs while
// the feed is locked, so they may call the feed. They run on the thread that
// brought the news, which must not be held up: they should only pass it on.
class TabFeed final : public EngineViewStream {
 public:
  explicit TabFeed(std::string tab);
  TabFeed(const TabFeed&) = delete;
  TabFeed& operator=(const TabFeed&) = delete;

  // Calls |done| once: at once if the latest picture is as wished, otherwise as
  // soon as there is such a picture, or with nothing when the tab ends.
  void WhenPicture(const PictureWish& wish,
                   std::function<void(std::optional<FeedPicture>)> done);

  // |notify| says that there is something new to Take(), and is then not called
  // again before that has been taken. A picture that is there already counts as
  // new but is not announced, so take once after subscribing. After
  // Unsubscribe(), a call that has begun may still go on.
  SubscriberId Subscribe(std::function<void()> notify);
  void Unsubscribe(SubscriberId subscriber);

  struct News {
    std::optional<FeedPicture> picture;  // Nothing if there is nothing new.
    // How many pictures this subscriber missed since it subscribed, because a
    // newer one of the same surface came before it took them.
    uint64_t dropped = 0;
    bool ended = false;  // The tab is gone, and nothing more will come.
  };
  News Take(SubscriberId subscriber);

  // |take| gets every piece of sound from now on, and null when the tab ends,
  // which may be at once. Its calls come one after the other, never inside one
  // another: what comes while one is going on follows it. Null is the last one.
  // StopListening() waits for the one that is going on, unless it is called
  // from there, and none follows. So do not hold a lock that |take| needs.
  using SoundTaker = std::function<void(const std::shared_ptr<const Sound>&)>;
  SubscriberId Listen(SoundTaker take);
  void StopListening(SubscriberId listener);
  bool HasEnded() const;
  // Whether somebody takes its pictures or listens to it, like a recording.
  // |besides| does not count.
  bool IsFollowed(std::optional<SubscriberId> besides = {}) const;

  // The tab has ended. Lets go of its pictures; others may still hold them.
  void End();

  // EngineViewStream:
  void OnGeometry(uint64_t generation, const ViewSize& size) override;
  void OnDropDown(const std::optional<ViewRect>& bounds) override;
  void OnPicture(const PictureInfo& info, const PixelReader& read) override;
  void OnCardPicture(const PictureInfo& info,
                     std::shared_ptr<CardPicture> card) override;
  void OnSound(const SoundInfo& info, const SampleReader& read) override;
  bool WantsSound() const override;

 private:
  struct Subscriber {
    std::function<void()> notify;
    bool new_page = false;
    bool new_drop_down = false;
    bool list_closed = false;
    uint64_t dropped = 0;
  };
  // Keeps the promise of Listen(). Whoever brings something while a call is
  // going on leaves it to the one who calls.
  class Listener {
   public:
    explicit Listener(SoundTaker take) : take_(std::move(take)) {}

    // Both return true if it has stopped and no call is going on, so that it
    // can be forgotten. Give() does so only to the one who has called.
    bool Give(const std::shared_ptr<const Sound>& sound);
    bool Stop();

   private:
    const SoundTaker take_;
    std::mutex mutex_;
    std::condition_variable idle_;  // |calling_| has become false.
    // Guarded by |mutex_|.
    std::deque<std::shared_ptr<const Sound>> waiting_;
    bool calling_ = false;
    std::thread::id caller_;  // While |calling_|.
    bool over_ = false;       // Nothing more is taken in.
    bool stopped_ = false;
  };
  using Listeners = std::map<SubscriberId, std::shared_ptr<Listener>>;
  void Give(const Listeners& listeners,
            const std::shared_ptr<const Sound>& sound);
  void Forget(SubscriberId listener);
  using Waiter =
      std::pair<PictureWish, std::function<void(std::optional<FeedPicture>)>>;
  using Calls = std::vector<std::function<void()>>;

  // Takes in what |make| returns, which may take its time, or null.
  using MakePicture =
      std::function<std::shared_ptr<const Picture>(PicturePool&)>;
  void TakeIn(const PictureInfo& info, const MakePicture& make);

  // These require |mutex_|.
  std::shared_ptr<PicturePool> PoolFor(const PictureInfo& info) const;
  std::optional<FeedPicture> Latest() const;
  bool Keep(std::shared_ptr<const Picture>& picture);
  Calls Announce(Surface surface);
  Calls AnnounceClosedList();
  static bool HasNews(const Subscriber& subscriber);

  mutable std::mutex mutex_;
  // Everything below is guarded by |mutex_|.
  std::shared_ptr<PicturePool> pool_;  // Null once the tab has ended.
  uint64_t generation_ = 0;
  std::shared_ptr<const Picture> page_;
  std::shared_ptr<const Picture> drop_down_;
  std::optional<ViewRect> drop_down_bounds_;
  SubscriberId last_subscriber_ = 0;
  std::map<SubscriberId, Subscriber> subscribers_;
  std::vector<Waiter> waiters_;
  // Also after the end, until they have stopped and their last call has ended.
  Listeners listeners_;
};

}  // namespace t1000

#endif  // T1000_FEED_TAB_FEED_H_
