// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_UNIT_JOURNAL_H_
#define T1000_TESTS_UNIT_JOURNAL_H_

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>

namespace t1000 {

// What happened, in order, written from any thread.
class Journal {
 public:
  void Add(const std::string& line) {
    std::lock_guard lock(mutex_);
    lines_.push_back(line);
    changed_.notify_all();
  }

  std::vector<std::string> Lines() const {
    std::lock_guard lock(mutex_);
    return lines_;
  }

  // False if the line does not come. Only a stuck test waits that long.
  bool WaitFor(const std::string& line) const {
    return WaitForAny([&](const std::string& each) { return each == line; });
  }
  bool WaitForStart(const std::string& start) const {
    return WaitForAny(
        [&](const std::string& each) { return each.starts_with(start); });
  }

 private:
  template <typename Matches>
  bool WaitForAny(Matches matches) const {
    std::unique_lock lock(mutex_);
    return changed_.wait_for(lock, std::chrono::seconds(60), [&] {
      return std::any_of(lines_.begin(), lines_.end(), matches);
    });
  }

  mutable std::mutex mutex_;
  mutable std::condition_variable changed_;
  std::vector<std::string> lines_;
};

}  // namespace t1000

#endif  // T1000_TESTS_UNIT_JOURNAL_H_
