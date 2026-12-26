// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_WORKER_H_
#define T1000_RECORDER_WORKER_H_

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

namespace t1000::recorder {

// Microseconds on the clock that all times of this plugin are from.
int64_t NowUs();

// A thread for what takes long, and for what is due later.
class Worker {
 public:
  // |tick| is called on the thread when there is a new job and when the time it
  // returned has come. It returns when it has to be called next, or nothing.
  explicit Worker(std::function<std::optional<int64_t>()> tick);
  Worker(const Worker&) = delete;
  Worker& operator=(const Worker&) = delete;
  ~Worker() { Finish(); }

  // Does the jobs that are waiting, also those that they post, and ends the
  // thread. Not for jobs.
  void Finish();

  // Runs |job| after those before it. An empty one only asks for a tick.
  void Post(std::function<void()> job);

 private:
  void Run();

  const std::function<std::optional<int64_t>()> tick_;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::deque<std::function<void()>> jobs_;  // Guarded by |mutex_|.
  bool ending_ = false;                     // The same.
  std::thread thread_;
};

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_WORKER_H_
