// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_UNIT_FAKE_CLOCK_H_
#define T1000_TESTS_UNIT_FAKE_CLOCK_H_

#include <atomic>
#include <memory>

#include "core/task_queue.h"

namespace t1000 {

// Time that moves only when a test says so.
class FakeClock {
 public:
  void Advance(TaskQueue::Duration duration) { *now_ += duration.count(); }

  TaskQueue::Clock AsClock() const {
    return [now = now_] {
      return TaskQueue::TimePoint(TaskQueue::Duration(now->load()));
    };
  }

 private:
  std::shared_ptr<std::atomic<TaskQueue::Duration::rep>> now_ =
      std::make_shared<std::atomic<TaskQueue::Duration::rep>>(0);
};

}  // namespace t1000

#endif  // T1000_TESTS_UNIT_FAKE_CLOCK_H_
