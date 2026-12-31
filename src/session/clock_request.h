// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_CLOCK_REQUEST_H_
#define T1000_SESSION_CLOCK_REQUEST_H_

#include <memory>
#include <string>

#include "core/task_queue.h"
#include "session/session_manager.h"

namespace t1000 {

// For those who need SoundInfo::clock of a tab. One comparison of the clocks
// may fail, so they ask with each piece that they cannot use, and this passes
// it on as often as makes sense. Used on the core thread only.
class ClockRequest {
 public:
  ClockRequest(std::shared_ptr<TaskQueue> core,
               std::shared_ptr<SessionManager> manager,
               std::string tab);

  void Ask();

 private:
  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<SessionManager> manager_;
  const std::string tab_;
  TaskQueue::TimePoint next_;
};

}  // namespace t1000

#endif  // T1000_SESSION_CLOCK_REQUEST_H_
