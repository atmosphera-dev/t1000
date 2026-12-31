// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/page_need.h"

namespace t1000 {

PageNeed::Wish PageNeed::Needed(TaskQueue::TimePoint now) {
  last_need_ = now;
  if (state_ == State::kGoesOn ||
      (state_ == State::kResumed && now - asked_ < kPatience)) {
    return Wish::kNone;
  }
  if (state_ == State::kPaused) {
    resumed_ = now;
  }
  asked_ = now;
  state_ = State::kResumed;
  return Wish::kResume;
}

void PageNeed::GotNoAnswer(TaskQueue::TimePoint now) {
  second_try_ = now + kSecondTry;
}

PageNeed::Wish PageNeed::Described(const Description& description,
                                   TaskQueue::TimePoint now) {
  // Whoever opened it may want to see the first one next.
  const bool is_needed = description.is_needed || !last_need_;
  if (is_needed) {
    last_need_ = now;
  }
  if (state_ == State::kResumed && description.is_complete) {
    if (!description.made || *description.made <= resumed_) {
      // It was on its way, or it was made so soon that nobody can tell. What
      // comes of asking now is later for sure.
      asked_ = now;
      return Wish::kResume;
    }
    state_ = State::kGoesOn;
  }
  if (state_ != State::kGoesOn || is_needed || now - *last_need_ < kLinger ||
      now < second_try_) {
    return Wish::kNone;
  }
  if (!description.made) {
    return Wish::kTellTimes;
  }
  state_ = State::kPaused;
  return Wish::kPause;
}

}  // namespace t1000
