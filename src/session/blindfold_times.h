// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_BLINDFOLD_TIMES_H_
#define T1000_SESSION_BLINDFOLD_TIMES_H_

#include <optional>
#include <utility>
#include <vector>

namespace t1000 {

// When a session had a blindfold, in milliseconds since 1970. For what a page
// tells later with the time in which it happened.
class BlindfoldTimes {
 public:
  // The page and this process have the same clock, but they may round it. What
  // is so near a blindfold counts as from under it.
  static constexpr double kMarginMs = 50;

  void Begin(double now_ms);
  void End(double now_ms);

  // Whether there was one at this time. 0: at any time at all.
  bool Cover(double time_ms) const { return Overlap(time_ms, time_ms); }
  // Whether there was one between these, or a part of one.
  bool Overlap(double from_ms, double to_ms) const;

 private:
  std::vector<std::pair<double, double>> over_;
  std::optional<double> since_;
};

}  // namespace t1000

#endif  // T1000_SESSION_BLINDFOLD_TIMES_H_
