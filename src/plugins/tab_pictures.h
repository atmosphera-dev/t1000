// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PLUGINS_TAB_PICTURES_H_
#define T1000_PLUGINS_TAB_PICTURES_H_

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "commands/session_services.h"
#include "feed/tab_feed.h"

namespace t1000 {

// All times are in microseconds on std::chrono::steady_clock.

struct PictureNotice {
  enum class Kind {
    kPicture,  // There is one to take.
    kResized,  // The pictures from now on have this size, in pixels.
    kHidden,   // A blindfold is on.
    kShown,    // It is off again.
    kEnded,    // The last notice: nothing more will come.
  };
  Kind kind = Kind::kEnded;
  int64_t time_us = 0;
  int width = 0;
  int height = 0;
};

struct TimedPicture {
  FeedPicture picture;
  int64_t time_us = 0;  // When the tab showed it first.
};

class PictureFollower;
class PictureSource;

// One that is told of the blindfolds for as long as somebody keeps it. Make it
// before there are sessions.
std::shared_ptr<PictureSource> MakePictureSource(SessionServices services);

// Gives out what tabs show, as far as somebody who is not a person may see it:
// nothing while the session has a blindfold, and nothing afterwards that was
// drawn in that time. Used on the core thread, but may be made on another.
class PictureSource final {
 public:
  explicit PictureSource(SessionServices services);
  PictureSource(const PictureSource&) = delete;
  PictureSource& operator=(const PictureSource&) = delete;

  TaskQueue& core() const { return *services_.core; }

  // To be told at once.
  void BlindfoldChanged(const std::string& session, bool on);

  const SessionServices& services() const { return services_; }
  size_t follower_count() const { return followers_.size(); }
  // Whether something that is from |time_us| or later may be given out: not if
  // that may have been under a blindfold. Nothing if that depends on the time,
  // and it is not known.
  std::optional<bool> IsAllowed(const std::string& session,
                                std::optional<int64_t> time_us) const;

 private:
  friend class PictureFollower;

  const SessionServices services_;
  std::vector<std::weak_ptr<PictureFollower>> followers_;
  // For each session that ever had a blindfold: when the last one ended, or the
  // end of time.
  std::map<std::string, int64_t> hidden_until_us_;
};

// Follows one tab from Start() to End(). |notify| is called on the core thread,
// and must not block or call this.
class PictureFollower final
    : public std::enable_shared_from_this<PictureFollower> {
 public:
  PictureFollower(std::shared_ptr<PictureSource> source,
                  std::string tab,
                  std::function<void(const PictureNotice&)> notify);
  PictureFollower(const PictureFollower&) = delete;
  PictureFollower& operator=(const PictureFollower&) = delete;

  // The newest picture that has not been taken, or nothing. From any thread.
  std::optional<TimedPicture> Take();

  // On the core thread:
  void Start();
  void End();

 private:
  friend class PictureSource;

  void GotFeed(const std::shared_ptr<TabFeed>& feed);
  // Something is new in the feed.
  void Look();
  // Gives |newest_| to the plugin if it may have it.
  void Offer();
  void OfferLater();
  // Whether it was drawn when no blindfold was on. Nothing if that cannot be
  // told, or not yet.
  std::optional<bool> IsAllowed(const FeedPicture& picture) const;
  int64_t TimeOf(const FeedPicture& picture) const;
  void Give(FeedPicture picture);
  void BlindfoldChanged(bool on);
  void Tell(PictureNotice::Kind kind, int64_t time_us, int width, int height);
  int64_t Now() const;

  const std::shared_ptr<PictureSource> source_;
  const std::string tab_;
  const std::function<void(const PictureNotice&)> notify_;

  // On the core thread only:
  std::string session_;
  std::shared_ptr<TabFeed> feed_;  // Null before the start and after the end.
  SubscriberId subscriber_ = 0;
  std::optional<FeedPicture> newest_;  // Not given yet.
  std::optional<TaskQueue::TaskId> retry_;
  int64_t last_us_ = 0;  // The time of the last one given.
  int width_ = 0;
  int height_ = 0;
  bool ended_ = false;

  std::mutex mutex_;
  std::optional<TimedPicture> untaken_;  // Guarded by |mutex_|.
};

}  // namespace t1000

#endif  // T1000_PLUGINS_TAB_PICTURES_H_
