// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/clock_request.h"

#include <chrono>
#include <utility>

namespace t1000 {
namespace {

// Until the engine has compared the clocks, which takes some milliseconds.
constexpr TaskQueue::Duration kRetry = std::chrono::milliseconds(50);

}  // namespace

ClockRequest::ClockRequest(std::shared_ptr<TaskQueue> core,
                           std::shared_ptr<SessionManager> manager,
                           std::string tab)
    : core_(std::move(core)),
      manager_(std::move(manager)),
      tab_(std::move(tab)) {}

void ClockRequest::Ask() {
  if (core_->Now() >= next_) {
    next_ = core_->Now() + kRetry;
    manager_->StartClock(tab_);
  }
}

}  // namespace t1000
