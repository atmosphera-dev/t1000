// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_DIALOG_COMMANDS_H_
#define T1000_COMMANDS_DIALOG_COMMANDS_H_

#include "commands/command.h"
#include "commands/registry.h"
#include "commands/session_services.h"
#include "session/open_dialog.h"

namespace t1000 {

// Whether |call|, which names a tab, is of no use while a dialog is open there.
// Not so "dialog.answer", and "wait" for news of it or for a person. Commands
// without PageUse, like "tab.close", are not asked about.
bool NeedsPage(const CommandCall& call);

// The answer to "tab.close" if the page asks whether to leave it.
CommandResult DescribeObjection(const OpenDialog& open, const Caller& caller);

void RegisterDialogCommands(CommandRegistry& registry,
                            const SessionServices& services);

// {"dialog", "kind", "text", "origin"} and for a prompt "suggestion".
Json DialogJson(const OpenDialog& open);

// Why a call cannot do anything in the tab. |caller| hears what the dialog says
// only if they may.
CommandResult DescribeDialogOpen(const OpenDialog& open, const Caller& caller);
// The answer to a call that was at work when the dialog opened. If it |acts|,
// the dialog is what came of it.
CommandResult DescribeInterruption(const OpenDialog& open,
                                   const Caller& caller,
                                   bool acts);

}  // namespace t1000

#endif  // T1000_COMMANDS_DIALOG_COMMANDS_H_
