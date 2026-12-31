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
// The engine may still tell a little after a pause. When it goes on, a complete
// description comes first. Until then what is known is from before the pause,
// and nobody may read it as the page.
class PageNeed {
 public:
  enum class Wish { kNone, kPause, kResume };

  // How long the page goes on for somebody who needed it a moment ago and may
  // do so again: the next call of the same agent, or a program's.
  static constexpr TaskQueue::Duration kLinger = std::chrono::seconds(1);

  // Somebody needs the page as it is at |now|.
  Wish Needed(TaskQueue::TimePoint now);
  // The engine has described the page, all of it if |is_complete|. |is_needed|:
  // somebody waits for it or follows it.
  Wish Described(bool is_complete, bool is_needed, TaskQueue::TimePoint now);

  // What is known is from before a pause.
  bool is_behind() const { return state_ != State::kGoesOn; }

 private:
  enum class State {
    kGoesOn,
    kPaused,
    kResumed,  // Waits for the complete description.
  };

  State state_ = State::kGoesOn;
  std::optional<TaskQueue::TimePoint> last_need_;
};

}  // namespace t1000

#endif  // T1000_SESSION_PAGE_NEED_H_
