// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/crash_reports.h"

#include <utility>

namespace t1000 {

CrashReports::Crash CrashReports::Report(Source source, uint64_t new_id) {
  const std::optional<Known> last = std::exchange(last_, std::nullopt);
  if (last && last->source != source) {
    return {last->id, false};
  }
  last_ = Known{new_id, source};
  return {new_id, true};
}

}  // namespace t1000
