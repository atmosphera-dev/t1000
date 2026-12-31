// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/page_need.h"

namespace t1000 {

PageNeed::Wish PageNeed::Needed(TaskQueue::TimePoint now) {
  last_need_ = now;
  if (state_ != State::kPaused) {
    return Wish::kNone;
  }
  state_ = State::kResumed;
  return Wish::kResume;
}

PageNeed::Wish PageNeed::Described(bool is_complete,
                                   bool is_needed,
                                   TaskQueue::TimePoint now) {
  if (state_ == State::kResumed && is_complete) {
    state_ = State::kGoesOn;
  }
  if (is_needed || !last_need_) {
    last_need_ = now;
    return Wish::kNone;
  }
  if (state_ != State::kGoesOn || now - *last_need_ < kLinger) {
    return Wish::kNone;
  }
  state_ = State::kPaused;
  return Wish::kPause;
}

}  // namespace t1000
