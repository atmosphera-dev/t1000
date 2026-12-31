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
#include "session/types.h"

namespace t1000 {

// Tells which requests a page begins because of an action. Begins before the
// action, and ends with the last reference to it.
class ActionWatch {
 public:
  ActionWatch(std::shared_ptr<SessionManager> manager, std::string tab);
  ~ActionWatch();
  ActionWatch(const ActionWatch&) = delete;
  ActionWatch& operator=(const ActionWatch&) = delete;

  RequestWatchId id() const { return id_; }

 private:
  const std::shared_ptr<SessionManager> manager_;
  const std::string tab_;
  const RequestWatchId id_;
};

struct PageSettleOptions {
  // The page counts as finished when it is not loading and has not changed for
  // this long.
  TaskQueue::Duration quiet = std::chrono::milliseconds(300);
  // One that goes on changing is taken as it is after this long.
  TaskQueue::Duration limit = std::chrono::seconds(5);
  // After an action the page has also to end the requests it has begun, and to
  // be described anew if our description is far behind. If it is not loading
  // another page, that must not take longer than |action_limit|.
  std::shared_ptr<const ActionWatch> action = {};
  TaskQueue::Duration action_limit = std::chrono::seconds(3);
};

// Waits until the page has seemingly done what it is going to do, and calls
// |done| once. Also when the tab ends. On the core thread only.
//
// This is the one place for "I need this page as it is now, after what was
// done": from its start to |done| it follows the page.
void WhenPageSettled(std::shared_ptr<TaskQueue> core,
                     std::shared_ptr<SessionManager> manager,
                     const std::string& tab,
                     const PageSettleOptions& options,
                     std::function<void()> done);

}  // namespace t1000

#endif  // T1000_SESSION_PAGE_SETTLED_H_
