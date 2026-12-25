// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/session_clock.h"

namespace t1000 {

void SessionClock::Set(int64_t offset_us, uint64_t uncertainty_us) {
  std::lock_guard lock(mutex_);
  // Both clocks are the kernel's, so the difference does not change.
  if (!best_ || uncertainty_us < best_->uncertainty_us) {
    best_ = {offset_us, uncertainty_us};
  }
}

std::optional<int64_t> SessionClock::ToMachineTime(uint64_t session_us) const {
  std::lock_guard lock(mutex_);
  if (!best_) {
    return std::nullopt;
  }
  return static_cast<int64_t>(session_us) - best_->offset_us -
         static_cast<int64_t>(best_->uncertainty_us);
}

}  // namespace t1000
