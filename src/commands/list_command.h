// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_LIST_COMMAND_H_
#define T1000_COMMANDS_LIST_COMMAND_H_

#include <memory>
#include <vector>

#include "commands/registry.h"

namespace t1000 {

// Adds "command.list", which describes all commands of |registry|, also those
// registered later. The registry must not have it yet.
void RegisterListCommand(const std::shared_ptr<CommandRegistry>& registry);

// {"commands": [{name, description, schema, audience}, ...]}
CommandResult DescribeCommands(
    const std::vector<std::shared_ptr<const CommandDefinition>>& commands);

}  // namespace t1000

#endif  // T1000_COMMANDS_LIST_COMMAND_H_
