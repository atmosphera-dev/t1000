// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_SESSION_GUARD_H_
#define T1000_COMMANDS_SESSION_GUARD_H_

#include <memory>

#include "commands/call_guard.h"
#include "commands/session_services.h"

namespace t1000 {

// Applies the rules of Sharing to all calls that name a "session", a "tab" or a
// "popup" in their parameters, and tells agents what happened there since their
// last call, and where their tab is.
//
// A call that names neither may be told to plugins only if there was no
// blindfold anywhere: nobody knows what it is about.
class SessionGuard final : public CallGuard {
 public:
  explicit SessionGuard(SessionServices services);
  std::unique_ptr<GuardedCall> Start(const CommandCall& call) override;

 private:
  const SessionServices services_;
};

}  // namespace t1000

#endif  // T1000_COMMANDS_SESSION_GUARD_H_
