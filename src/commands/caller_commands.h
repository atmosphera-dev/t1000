// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_CALLER_COMMANDS_H_
#define T1000_COMMANDS_CALLER_COMMANDS_H_

#include <memory>

#include "commands/event_bus.h"
#include "commands/registry.h"
#include "commands/session_services.h"
#include "session/caller.h"

namespace t1000 {

// Lets go of everything that |caller| had, and tells of it. On the core thread.
void SayGone(const SessionServices& services,
             EventBus& events,
             const Caller& caller);

// Adds "caller.leave". The registry must not have it yet.
void RegisterCallerCommands(CommandRegistry& registry,
                            const SessionServices& services,
                            const std::shared_ptr<EventBus>& events);

}  // namespace t1000

#endif  // T1000_COMMANDS_CALLER_COMMANDS_H_
