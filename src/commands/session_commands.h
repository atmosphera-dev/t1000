// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_SESSION_COMMANDS_H_
#define T1000_COMMANDS_SESSION_COMMANDS_H_

#include <memory>
#include <optional>

#include "commands/event_bus.h"
#include "commands/registry.h"
#include "session/session_manager.h"
#include "session/types.h"

namespace t1000 {

// Adds "session.open", "session.list", "session.close", "tab.open", "tab.close"
// and "tab.goto". The registry must not have them yet.
void RegisterSessionCommands(CommandRegistry& registry,
                             std::shared_ptr<SessionManager> manager);

// Emits what the manager's observers are told as "session.ended", "tab.ended"
// and "tab.crashed".
void ForwardSessionEvents(SessionManager& manager,
                          std::shared_ptr<EventBus> events);

// What the commands and events say for each thing the manager may tell:
CommandResult DescribeOpenedSession(const OpenSessionResult& opened);
CommandResult DescribeOpenedTab(const OpenTabResult& opened);
CommandResult DescribeNavigation(const NavigationResult& navigation);
CommandResult DescribeClosedSession(const CloseResult& closed);
CommandResult DescribeClosedTab(const CloseResult& closed);
CommandResult DescribeSessions(const std::vector<SessionInfo>& sessions);
// Nothing for what plugins are not told.
std::optional<Event> DescribeSessionEvent(const SessionEvent& event);

}  // namespace t1000

#endif  // T1000_COMMANDS_SESSION_COMMANDS_H_
