// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_SESSION_CLOCK_H_
#define T1000_ENGINE_SESSION_CLOCK_H_

#include <cstdint>
#include <mutex>
#include <optional>

namespace t1000 {

// Pictures and sound have times of the session's own clock. This turns them
// into those of this machine's std::chrono::steady_clock, once the engine has
// compared the two. May be used on any thread.
class SessionClock {
 public:
  // The session's clock is ahead by |offset_us|, give or take |uncertainty_us|.
  void Set(int64_t offset_us, uint64_t uncertainty_us);

  // The earliest that it can have been, in microseconds, or nothing if that is
  // not known.
  std::optional<int64_t> ToMachineTime(uint64_t session_us) const;

 private:
  struct Comparison {
    int64_t offset_us;
    uint64_t uncertainty_us;
  };

  mutable std::mutex mutex_;
  std::optional<Comparison> best_;  // Guarded by |mutex_|.
};

}  // namespace t1000

#endif  // T1000_ENGINE_SESSION_CLOCK_H_
