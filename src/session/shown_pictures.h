// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_SHOWN_PICTURES_H_
#define T1000_SESSION_SHOWN_PICTURES_H_

#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>

#include "core/task_queue.h"
#include "feed/tab_feed.h"
#include "session/caller.h"
#include "session/session_manager.h"

namespace t1000 {

enum class PictureAnswer {
  kShow,
  // It may be from under a blindfold. The tab has been told to draw a new one.
  kPrivate,
  // Nobody can tell yet. Ask again after |kAskAgain|.
  kNotYetKnown,
};

// A tab keeps its latest picture, however old it is. So whoever gives pictures
// out asks here for each one, at the time of giving: what counts is when the
// picture was drawn. That there is no blindfold now is for Sharing::Check().
// Used on the core thread only.
class ShownPictures {
 public:
  static constexpr TaskQueue::Duration kAskAgain =
      std::chrono::milliseconds(50);

  explicit ShownPictures(std::weak_ptr<SessionManager> manager);
  ShownPictures(const ShownPictures&) = delete;
  ShownPictures& operator=(const ShownPictures&) = delete;

  // To be told at once when a blindfold of |session| is over.
  void BlindfoldEnded(const std::string& session, TaskQueue::TimePoint now);

  // Whether |time| is after all blindfolds that |session| has had.
  bool IsAfterBlindfolds(const std::string& session,
                         TaskQueue::TimePoint time) const;

  // Whether |caller| may have this picture of |tab|.
  PictureAnswer Ask(const Caller& caller,
                    const std::string& session,
                    const std::string& tab,
                    const FeedPicture& picture) const;

 private:
  const std::weak_ptr<SessionManager> manager_;
  // When the last blindfold of a session ended, for each that had one.
  std::map<std::string, TaskQueue::TimePoint> ends_;
};

// Whether all of |picture| was drawn after |time|. Nothing if the clock of its
// session is not known yet.
std::optional<bool> IsDrawnAfter(const FeedPicture& picture,
                                 TaskQueue::TimePoint time);

}  // namespace t1000

#endif  // T1000_SESSION_SHOWN_PICTURES_H_
