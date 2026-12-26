// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "worker.h"

#include <chrono>
#include <utility>

namespace t1000::recorder {

int64_t NowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

Worker::Worker(std::function<std::optional<int64_t>()> tick)
    : tick_(std::move(tick)), thread_([this] { Run(); }) {}

void Worker::Finish() {
  {
    std::lock_guard lock(mutex_);
    ending_ = true;
    changed_.notify_all();
  }
  if (thread_.joinable()) {
    thread_.join();
  }
}

void Worker::Post(std::function<void()> job) {
  std::lock_guard lock(mutex_);
  jobs_.push_back(std::move(job));
  changed_.notify_all();
}

void Worker::Run() {
  while (true) {
    const std::optional<int64_t> next = tick_();
    std::function<void()> job;
    {
      std::unique_lock lock(mutex_);
      const auto has_work = [this] { return ending_ || !jobs_.empty(); };
      if (!next) {
        changed_.wait(lock, has_work);
      } else if (!changed_.wait_until(lock,
                                      std::chrono::steady_clock::time_point(
                                          std::chrono::microseconds(*next)),
                                      has_work)) {
        continue;
      }
      if (jobs_.empty()) {
        return;
      }
      job = std::move(jobs_.front());
      jobs_.pop_front();
    }
    if (job) {
      job();
    }
  }
}

}  // namespace t1000::recorder
