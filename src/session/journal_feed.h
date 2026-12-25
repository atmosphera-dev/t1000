// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_JOURNAL_FEED_H_
#define T1000_SESSION_JOURNAL_FEED_H_

#include <memory>
#include <optional>

#include "session/journal.h"
#include "session/session_manager.h"
#include "session/sharing.h"
#include "session/types.h"

namespace t1000 {

// What the journal says about an event of the session manager. Nothing about
// the cursor: only viewers care, and it changes all the time.
std::optional<JournalEvent> DescribeForJournal(const SessionEvent& event);

// Writes the manager's events into the journals from now on, and ends what is
// shared in a session with the session.
void KeepJournals(SessionManager& manager, std::shared_ptr<Sharing> sharing);

}  // namespace t1000

#endif  // T1000_SESSION_JOURNAL_FEED_H_
