// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_SESSION_COMMANDS_H_
#define T1000_COMMANDS_SESSION_COMMANDS_H_

#include <memory>
#include <string>
#include <vector>

#include "commands/event_bus.h"
#include "commands/registry.h"
#include "commands/session_services.h"
#include "session/caller.h"
#include "session/journal.h"
#include "session/session_agents.h"
#include "session/sharing.h"
#include "session/types.h"

namespace t1000 {

// Adds "session.open", "session.list", "session.close", "tab.open", "tab.close"
// and "tab.goto". The registry must not have them yet.
void RegisterSessionCommands(const std::shared_ptr<CommandRegistry>& registry,
                             const SessionServices& services);

// Emits every new entry of the journals as an event of its kind, and what a
// blindfold keeps out of them for people only. That has no number.
void ForwardJournals(const SessionServices& services,
                     std::shared_ptr<EventBus> events);

// Emits "tab.cursor", which is no matter for the journals; what a blindfold
// hides for people only.
void ForwardCursors(SessionManager& manager,
                    std::shared_ptr<Sharing> sharing,
                    std::shared_ptr<EventBus> events);

// Emits "session.opened", "tab.opened", "tab.address" and "tab.title" for those
// who show the sessions to somebody; what a blindfold hides for people only.
void ForwardNews(SessionManager& manager,
                 std::shared_ptr<Sharing> sharing,
                 std::shared_ptr<EventBus> events);

// What the commands and events say for each thing the manager may tell:
CommandResult DescribeOpenedSession(const OpenSessionResult& opened);
CommandResult DescribeOpenedTab(const OpenTabResult& opened);
CommandResult DescribeNavigation(const NavigationResult& navigation);
CommandResult DescribeStop(const StopResult& stopped);
CommandResult DescribeClosedSession(const CloseResult& closed);
CommandResult DescribeClosedTab(const CloseResult& closed);
// Without the titles of pages that |caller| may not see.
CommandResult DescribeSessions(const std::vector<SessionInfo>& sessions,
                               const Sharing& sharing,
                               const SessionAgents& agents,
                               const Caller& caller);
// An entry without a number has not been written down.
Event DescribeJournalEntry(const std::string& session,
                           const JournalEntry& entry);

}  // namespace t1000

#endif  // T1000_COMMANDS_SESSION_COMMANDS_H_
