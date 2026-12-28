// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_CRASH_REPORTS_H_
#define T1000_SESSION_CRASH_REPORTS_H_

#include <cstdint>
#include <optional>

namespace t1000 {

// The engine tells of the crash of a page, and once more if that ends a load.
// This finds the reports of the same crash.
class CrashReports {
 public:
  enum class Source { kLoad, kPage };

  // The ID of the crash: |new_id|, or the one it got from the other source.
  struct Crash {
    uint64_t id = 0;
    bool is_new = true;
  };
  Crash Report(Source source, uint64_t new_id);

  // A page has loaded since.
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
