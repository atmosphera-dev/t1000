// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "cli/exit_codes.h"

namespace t1000 {

int ExitCodeFor(const GuestCheckResult& result) {
  if (!result.failure) {
    return kExitOk;
  }
  return result.failure->reason == FailureReason::kWrongAlloyBuild
             ? kExitWrongAlloyBuild
             : kExitCheckFailed;
}

}  // namespace t1000
