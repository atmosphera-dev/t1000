// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_NO_RECORDING_H_
#define T1000_COMMANDS_NO_RECORDING_H_

#include <string>

#include "commands/registry.h"

namespace t1000 {

// Adds "recording.start" for a T1000 whose recorder could not be loaded. It
// takes the same parameters and always fails with |why|, so that an agent can
// tell its user. There must be no recorder.
void RegisterNoRecording(CommandRegistry& registry, const std::string& why);

}  // namespace t1000

#endif  // T1000_COMMANDS_NO_RECORDING_H_
