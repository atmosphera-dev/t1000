// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_EVENT_JSON_H_
#define T1000_COMMANDS_EVENT_JSON_H_

#include <cstddef>
#include <map>
#include <vector>

#include "commands/json.h"
#include "session/caller.h"
#include "session/journal.h"

namespace t1000 {

// Each of |details| as what it is: most are texts.
Json DetailsJson(const std::map<std::string, std::string>& details);

// {"number", "event", "tab" if it is about one, and the details}.
Json EventJson(const JournalEntry& entry);
Json EventsJson(const std::vector<JournalEntry>& entries);

// Whether |caller| did it. See Sharing.
bool IsBy(const Caller& caller, const JournalEvent& event);

// How many new events come along with the answer to another call.
inline constexpr size_t kMaxNewEvents = 30;

// The newest of |page|, for a caller that has not asked for them. If there were
// more, a first item says how to get those. Null if there is nothing.
Json NewEventsJson(JournalPage page);

}  // namespace t1000

#endif  // T1000_COMMANDS_EVENT_JSON_H_
