// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_JOURNAL_FEED_H_
#define T1000_SESSION_JOURNAL_FEED_H_

#include <memory>

#include "session/journal.h"
#include "session/session_manager.h"
#include "session/types.h"

namespace t1000 {

// What the journal says about an event of the session manager.
JournalEvent DescribeForJournal(const SessionEvent& event);

// Writes the manager's events into the journals from now on.
void KeepJournals(SessionManager& manager,
                  std::shared_ptr<SessionJournals> journals);

}  // namespace t1000

#endif  // T1000_SESSION_JOURNAL_FEED_H_
