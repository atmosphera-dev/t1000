// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_SESSION_PROBLEMS_H_
#define T1000_COMMANDS_SESSION_PROBLEMS_H_

#include "commands/command.h"
#include "session/journal.h"
#include "session/sharing.h"
#include "session/types.h"

namespace t1000 {

// What several commands say when something is in the way. The messages tell an
// agent what to do next. None of them tells of a page, except for those of
// DescribePageError() about a reference.

CommandResult UnknownSession();
CommandResult UnknownTab();
CommandResult UnknownPopup();
// |journal| is that of a session that has ended.
CommandResult SessionHasEnded(const JournalPage& journal);
// Says only what goes for the session as it is now.
CommandResult DescribeSharingError(SharingError error,
                                   BlindfoldState blindfold);
// For a person who only watches.
CommandResult NotInControl();
CommandResult DescribePageError(PageError error);
// See SessionActions::HasPrivateHistory().
CommandResult PrivateHistoryLeft();
// The tab is still opening, or was closed.
CommandResult TabNotOpen();
CommandResult SessionNotOpen();
CommandResult BadSize();

// Instead of what came of an action under a blindfold.
CommandResult NotTold();
// Instead of what was put together before a blindfold started or ended.
CommandResult BlindfoldChanged();

}  // namespace t1000

#endif  // T1000_COMMANDS_SESSION_PROBLEMS_H_
