// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_POPUP_COMMANDS_H_
#define T1000_COMMANDS_POPUP_COMMANDS_H_

#include "commands/registry.h"
#include "commands/session_services.h"

namespace t1000 {

// Adds "popup.accept" and "popup.refuse".
void RegisterPopupCommands(CommandRegistry& registry,
                           const SessionServices& services);

}  // namespace t1000

#endif  // T1000_COMMANDS_POPUP_COMMANDS_H_
