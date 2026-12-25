// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/list_command.h"

#include <cstdlib>
#include <utility>

namespace t1000 {
namespace {

const char* AudienceName(Audience audience) {
  switch (audience) {
    case Audience::kAgent:
      return "agent";
    case Audience::kPerson:
      return "person";
    case Audience::kInternal:
      return "internal";
  }
  return "unknown";
}

}  // namespace

CommandResult DescribeCommands(
    const std::vector<std::shared_ptr<const CommandDefinition>>& commands) {
  Json list = Json::array();
  for (const auto& command : commands) {
    list.push_back({{"name", command->name},
                    {"description", command->description},
                    {"schema", command->schema},
                    {"audience", AudienceName(command->audience)}});
  }
  CommandResult result;
  result.value["commands"] = std::move(list);
  return result;
}

void RegisterListCommand(const std::shared_ptr<CommandRegistry>& registry) {
  CommandDefinition command;
  command.name = "command.list";
  command.description =
      "Lists all commands with the JSON Schema of their parameters and who "
      "they are for.";
  command.schema = {{"type", "object"},
                    {"properties", Json::object()},
                    {"additionalProperties", false}};
  command.audience = Audience::kInternal;
  // Weak, because the registry keeps this.
  command.handler = [weak = std::weak_ptr(registry)](const CommandCall&,
                                                     CommandDone reply) {
    if (const auto commands = weak.lock()) {
      reply(DescribeCommands(commands->List()));
    }
  };
  if (registry->Register(std::move(command))) {
    std::abort();
  }
}

}  // namespace t1000
