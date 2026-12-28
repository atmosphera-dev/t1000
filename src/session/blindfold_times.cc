// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/blindfold_times.h"

#include <algorithm>

namespace t1000 {

void BlindfoldTimes::Begin(double now_ms) {
  if (!since_) {
    since_ = now_ms;
  }
}

void BlindfoldTimes::End(double now_ms) {
  if (since_) {
    over_.emplace_back(*since_, now_ms);
    since_.reset();
  }
}

bool BlindfoldTimes::Overlap(double from_ms, double to_ms) const {
  if (from_ms <= 0) {
    return since_ || !over_.empty();
  }
  return (since_ && to_ms > *since_ - kMarginMs) ||
         std::any_of(over_.begin(), over_.end(), [&](const auto& one) {
           return to_ms > one.first - kMarginMs &&
                  from_ms < one.second + kMarginMs;
         });
}

}  // namespace t1000
