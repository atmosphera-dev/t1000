// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/caller_commands.h"

#include <cstdlib>
#include <utility>

#include "commands/schema_parts.h"

namespace t1000 {

void SayGone(const SessionServices& services,
             EventBus& events,
             const Caller& caller) {
  LetGoOf(services, caller);
  events.Emit(DescribeGoneCaller(caller));
}

void RegisterCallerCommands(CommandRegistry& registry,
                            const SessionServices& services,
                            const std::shared_ptr<EventBus>& events) {
  CommandDefinition command;
  command.name = "caller.leave";
  command.description =
      "Says that nothing more will come from the one this is called for, like "
      "an agent whose client has ended. Its sessions close after 30 minutes "
      "without use, unless other agents have used them. For plugins and "
      "programs that call for others.";
  command.schema = ObjectSchema(Json::object());
  command.audience = Audience::kInternal;
  command.handler = [services, events](const CommandCall& call,
                                       const CommandDone& reply) {
    SayGone(services, *events, call.caller);
    reply(Succeeded(Json::object()));
  };
  if (registry.Register(std::move(command))) {
    std::abort();
  }
}

}  // namespace t1000
