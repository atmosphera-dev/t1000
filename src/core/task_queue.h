// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CORE_TASK_QUEUE_H_
#define T1000_CORE_TASK_QUEUE_H_

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace t1000 {

// Tasks that run one at a time, in the order they are due. A posted task is due
// at once; tasks due at the same time run in the order they were posted. All
// methods but Run() and RunDue() may be called from any thread.
class TaskQueue {
 public:
  using Task = std::function<void()>;
  using TimePoint = std::chrono::steady_clock::time_point;
  using Duration = std::chrono::steady_clock::duration;
  // Must never go backwards. Called with the queue locked, so it must not call
  // the queue.
  using Clock = std::function<TimePoint()>;
  using TaskId = std::pair<TimePoint, uint64_t>;

  explicit TaskQueue(Clock clock = std::chrono::steady_clock::now);
  TaskQueue(const TaskQueue&) = delete;
  TaskQueue& operator=(const TaskQueue&) = delete;

  // False if the queue has stopped; the task is then destroyed without running.
  bool Post(Task task);

  // Nothing if the queue has stopped.
  std::optional<TaskId> PostDelayed(Duration delay, Task task);

  // False if the task has run, is running, or was cancelled before.
  bool Cancel(const TaskId& id);

  // Runs tasks on the calling thread until Stop(). Only one thread may run
  // tasks.
  void Run();

  // Runs what is due, including tasks posted meanwhile, and returns.
  void RunDue();

  // Refuses new tasks and makes Run() return once everything due has run. Those
  // last tasks may still post follow-up work, which also runs. Tasks not due by
  // then are dropped.
  void Stop();

  TimePoint Now() const { return clock_(); }

 private:
  // These require |mutex_|. No task may be destroyed under it, because what a
  // task owns may use the queue when it goes. So Add() leaves a task that it
  // refuses with the caller.
  std::optional<TaskId> Add(Duration delay, Task& task);
  bool Accepts() const;
  bool IsDue() const;
  Task TakeFirst();

  void RunDueLocked(std::unique_lock<std::mutex>& lock);

  const Clock clock_;
  std::mutex mutex_;
  std::condition_variable changed_;
  // Everything below is guarded by |mutex_|.
  std::map<TaskId, Task> tasks_;
  uint64_t next_number_ = 0;
  bool stopping_ = false;
  bool drained_ = false;
  std::thread::id running_task_on_;  // No thread between tasks.
};

// The one thread that owns the core's state: it runs a TaskQueue. The queue is
// shared, so that a late callback from another thread can still post to it, in
// vain, after the thread has ended.
class CoreThread {
 public:
  explicit CoreThread(TaskQueue::Clock clock = std::chrono::steady_clock::now);
  CoreThread(const CoreThread&) = delete;
  CoreThread& operator=(const CoreThread&) = delete;
  ~CoreThread() { Stop(); }

  const std::shared_ptr<TaskQueue>& queue() const { return queue_; }

  // Stops the queue and waits for the thread. Not for tasks to call.
  void Stop();

 private:
  const std::shared_ptr<TaskQueue> queue_;
  std::thread thread_;
};

}  // namespace t1000

#endif  // T1000_CORE_TASK_QUEUE_H_
