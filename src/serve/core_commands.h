// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SERVE_CORE_COMMANDS_H_
#define T1000_SERVE_CORE_COMMANDS_H_

#include <memory>

#include "commands/event_bus.h"
#include "commands/registry.h"
#include "commands/session_services.h"

namespace t1000 {

// Adds all commands of the core to the registry, and tells |events| what the
// journals say.
void RegisterCoreCommands(const std::shared_ptr<CommandRegistry>& registry,
                          const SessionServices& services,
                          const std::shared_ptr<EventBus>& events);

}  // namespace t1000

#endif  // T1000_SERVE_CORE_COMMANDS_H_
