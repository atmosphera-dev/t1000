// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/task_queue.h"

#include <algorithm>

namespace t1000 {

TaskQueue::TaskQueue(Clock clock) : clock_(std::move(clock)) {}

bool TaskQueue::Post(Task task) {
  return PostDelayed(Duration::zero(), std::move(task)).has_value();
}

std::optional<TaskQueue::TaskId> TaskQueue::PostDelayed(Duration delay,
                                                        Task task) {
  std::lock_guard lock(mutex_);
  return Add(delay, std::move(task));
}

bool TaskQueue::Cancel(const TaskId& id) {
  // Destroyed after the lock is released: it may own anything.
  Task cancelled;
  std::lock_guard lock(mutex_);
  const auto found = tasks_.find(id);
  if (found == tasks_.end()) {
    return false;
  }
  cancelled = std::move(found->second);
  tasks_.erase(found);
  return true;
}

void TaskQueue::Run() {
  std::unique_lock lock(mutex_);
  while (true) {
    RunDueLocked(lock);
    if (stopping_) {
      break;
    }
    if (tasks_.empty()) {
      changed_.wait(lock);
    } else {
      // The clock may be a test's, so wait for a duration, not a time.
      changed_.wait_for(lock, tasks_.begin()->first.first - clock_());
    }
  }
  drained_ = true;
  std::map<TaskId, Task> dropped;
  dropped.swap(tasks_);
  lock.unlock();
}

void TaskQueue::RunDue() {
  std::unique_lock lock(mutex_);
  RunDueLocked(lock);
}

void TaskQueue::Stop() {
  std::lock_guard lock(mutex_);
  stopping_ = true;
  changed_.notify_all();
}

std::optional<TaskQueue::TaskId> TaskQueue::Add(Duration delay, Task task) {
  if (!Accepts()) {
    return std::nullopt;
  }
  const TaskId id(clock_() + std::max(delay, Duration::zero()), next_number_++);
  tasks_.emplace(id, std::move(task));
  changed_.notify_all();
  return id;
}

bool TaskQueue::Accepts() const {
  return !stopping_ ||
         (!drained_ && running_task_on_ == std::this_thread::get_id());
}

bool TaskQueue::IsDue() const {
  return !tasks_.empty() && tasks_.begin()->first.first <= clock_();
}

TaskQueue::Task TaskQueue::TakeFirst() {
  Task task = std::move(tasks_.begin()->second);
  tasks_.erase(tasks_.begin());
  return task;
}

void TaskQueue::RunDueLocked(std::unique_lock<std::mutex>& lock) {
  while (IsDue()) {
    Task task = TakeFirst();
    running_task_on_ = std::this_thread::get_id();
    lock.unlock();
    task();
    task = nullptr;  // What it owns also goes without the lock.
    lock.lock();
    running_task_on_ = std::thread::id();
  }
}

CoreThread::CoreThread(TaskQueue::Clock clock)
    : queue_(std::make_shared<TaskQueue>(std::move(clock))),
      thread_([queue = queue_] { queue->Run(); }) {}

void CoreThread::Stop() {
  queue_->Stop();
  if (thread_.joinable()) {
    thread_.join();
  }
}

}  // namespace t1000
