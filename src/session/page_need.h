// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_PAGE_NEED_H_
#define T1000_SESSION_PAGE_NEED_H_

#include <optional>

#include "core/task_queue.h"

namespace t1000 {

// Whether the engine has to describe the page of one tab. That costs a lot in a
// large page of which something moves all the time, so it pauses while nobody
// needs to know. A page that stands still costs nothing, and goes on.
//
// The engine may still tell a little after a pause, also all of the page, and
// that can arrive after it was asked to go on. So what is known is the page
// again only with a complete description that was made after that. Until then
// nobody may read it as the page.
class PageNeed {
 public:
  enum class Wish {
    kNone,
    kPause,
    kResume,     // Go on, or tell all of the page once more.
    kTellTimes,  // It has to be known when a description was made.
  };

  struct Description {
    bool is_complete = false;
    // Not before this. Nothing if that is not known.
    std::optional<TaskQueue::TimePoint> made;
    bool is_needed = false;  // Somebody waits for the page or follows it.
  };

  // How long the page goes on for somebody who needed it a moment ago and may
  // do so again. Agents mostly take 6 to 7 seconds from one call to the next.
  // The first one after a pause has to wait for the engine, in a long page for
  // more than half a second.
  static constexpr TaskQueue::Duration kLinger = std::chrono::seconds(10);

  // How long the engine has for its answer before it is asked again.
  static constexpr TaskQueue::Duration kPatience = std::chrono::seconds(2);

  // How long the page goes on for somebody who got no answer in time. They will
  // try again, and must not find it paused if it has answered meanwhile.
  static constexpr TaskQueue::Duration kSecondTry = std::chrono::seconds(30);

  // Somebody needs the page as it is at |now|. Has to be called again after
  // kPatience if they still wait then.
  Wish Needed(TaskQueue::TimePoint now);
  // Somebody has given up to wait for it.
  void GotNoAnswer(TaskQueue::TimePoint now);
  // The engine has described the page.
  Wish Described(const Description& description, TaskQueue::TimePoint now);

  // What is known is from before a pause.
  bool is_behind() const { return state_ != State::kGoesOn; }

 private:
  enum class State {
    kGoesOn,
    kPaused,
    kResumed,  // Waits for the complete description.
  };

  State state_ = State::kGoesOn;
  TaskQueue::TimePoint resumed_{};  // When it was asked to go on,
  TaskQueue::TimePoint asked_{};    // and when for the last time since.
  std::optional<TaskQueue::TimePoint> last_need_;
  TaskQueue::TimePoint second_try_{};  // Until then it goes on.
};

}  // namespace t1000

#endif  // T1000_SESSION_PAGE_NEED_H_
