// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_PAGE_SETTLED_H_
#define T1000_SESSION_PAGE_SETTLED_H_

#include <chrono>
#include <functional>
#include <memory>
#include <string>

#include "core/task_queue.h"
#include "session/session_manager.h"

namespace t1000 {

struct PageSettleOptions {
  // The page counts as finished when it is not loading and has not changed for
  // this long.
  TaskQueue::Duration quiet = std::chrono::milliseconds(300);
  // One that goes on changing is taken as it is after this long.
  TaskQueue::Duration limit = std::chrono::seconds(5);
};

// After an action, waits until the page has seemingly done what it is going to
// do, and calls |done| once. Also when the tab ends. On the core thread only.
void WhenPageSettled(std::shared_ptr<TaskQueue> core,
                     std::shared_ptr<SessionManager> manager,
                     const std::string& tab,
                     const PageSettleOptions& options,
                     std::function<void()> done);

}  // namespace t1000

#endif  // T1000_SESSION_PAGE_SETTLED_H_
