// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_INTEGRATION_NOTICES_H_
#define T1000_TESTS_INTEGRATION_NOTICES_H_

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>

#include "files/session_files.h"

namespace t1000 {

// The notices of the core thread, for a test to wait for.
class Notices {
 public:
  void Add(const PageNotice& notice) {
    std::lock_guard lock(mutex_);
    notices_.push_back(notice);
    changed_.notify_all();
  }

  // Notice |number| of this kind, from 1. An empty one, and a failed test, if
  // there is none in time.
  PageNotice Wait(const std::string& kind, size_t number = 1) {
    // Only a stuck test waits this long.
    constexpr std::chrono::seconds kPatience{90};
    std::unique_lock lock(mutex_);
    PageNotice found;
    const bool seen = changed_.wait_for(lock, kPatience, [&] {
      size_t count = 0;
      for (const PageNotice& notice : notices_) {
        if (notice.kind == kind && ++count == number) {
          found = notice;
          return true;
        }
      }
      return false;
    });
    EXPECT_TRUE(seen) << "no notice " << kind << " " << number;
    return found;
  }

  size_t Count(const std::string& kind) {
    std::lock_guard lock(mutex_);
    size_t count = 0;
    for (const PageNotice& notice : notices_) {
      count += notice.kind == kind;
    }
    return count;
  }

 private:
  std::mutex mutex_;
  std::condition_variable changed_;
  std::vector<PageNotice> notices_;  // Guarded by |mutex_|.
};

}  // namespace t1000

#endif  // T1000_TESTS_INTEGRATION_NOTICES_H_
