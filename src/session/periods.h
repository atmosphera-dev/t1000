// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_PERIODS_H_
#define T1000_SESSION_PERIODS_H_

#include <cstdint>

#include "session/caller.h"

namespace t1000 {

// Blindfolds divide the time of a session into periods, which count up from 0.
// Those with a blindfold have the odd numbers. See Sharing::Period().
constexpr bool IsBlindfolded(uint64_t period) {
  return period % 2 == 1;
}

// When something that a session keeps came into being: from the period in which
// it began to the one in which it was complete.
struct Periods {
  uint64_t first = 0;
  uint64_t last = 0;

  bool operator==(const Periods&) const = default;
};

// Whether there was a blindfold at any time of it.
constexpr bool IsPrivate(const Periods& periods) {
  return IsBlindfolded(periods.first) || periods.first != periods.last;
}

// Whether |caller| may find such a thing in a session, or learn that it is
// there. What is private stays so when the blindfold is over. As long as there
// is one, Sharing::Check() has a say as well.
inline bool MayFind(const Caller& caller, const Periods& periods) {
  return caller.kind == CallerKind::kPerson || !IsPrivate(periods);
}

// The period in which to tell of such a thing |now|: of a private one, one that
// is hidden from agents. See Sharing::Note().
constexpr uint64_t PeriodToTell(const Periods& periods, uint64_t now) {
  return IsPrivate(periods) ? periods.first : now;
}

}  // namespace t1000

#endif  // T1000_SESSION_PERIODS_H_
