// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_CRASH_REPORTS_H_
#define T1000_SESSION_CRASH_REPORTS_H_

#include <cstdint>
#include <optional>

namespace t1000 {

// The developer tools tell of each crash of a tab's page, the engine only of
// one that ends a load. Their reports come in any order; this finds those of
// the same crash.
class CrashReports {
 public:
  enum class Source { kLoad, kTools };

  // The ID of the crash: |new_id|, or the one it got from the other source.
  struct Crash {
    uint64_t id = 0;
    bool is_new = true;
  };
  Crash Report(Source source, uint64_t new_id);

  // The page is back.
  void Forget() { last_.reset(); }

 private:
  struct Known {
    uint64_t id;
    Source source;
  };
  // The latest crash, while only one of them has told of it.
  std::optional<Known> last_;
};

}  // namespace t1000

#endif  // T1000_SESSION_CRASH_REPORTS_H_
