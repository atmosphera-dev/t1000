// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/popup_commands.h"

#include <cstdlib>

#include "commands/acting.h"
#include "commands/schema_parts.h"
#include "commands/session_commands.h"
#include "commands/session_problems.h"

namespace t1000 {
namespace {

Json PopupProperty() {
  return TextProperty("Handle from popup.offered.");
}

CommandDefinition AcceptCommand(const SessionServices& services) {
  const TabOptions standard;
  CommandDefinition command;
  command.name = "popup.accept";
  command.description =
      "Only for a window a page opened by itself, not for links or element "
      "refs. "
      "Accepts the popup handle from popup.offered as a same-session tab; "
      "returns tab. "
      "Its page has loaded: page.read next. Event has the address.";
  command.schema =
      ObjectSchema({{"popup", PopupProperty()},
                    {"width", SizeProperty("Width", standard.width)},
                    {"height", SizeProperty("Height", standard.height)}},
                   {"popup"});
  command.page_use = PageUse::kAct;
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    TabOptions options;
    options.width = call.parameters.value("width", options.width);
    options.height = call.parameters.value("height", options.height);
    Act(services, call, reply,
        [popup = call.parameters["popup"], options,
         reply](SessionActions& actions) {
          actions.AcceptPopup(popup, options,
                              [reply](const OpenTabResult& opened) {
                                reply(DescribeOpenedTab(opened));
                              });
        });
  };
  return command;
}

CommandDefinition RefuseCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "popup.refuse";
  command.description =
      "Closes an offered popup unseen. Undecided popups end with their opener.";
  command.schema = ObjectSchema({{"popup", PopupProperty()}}, {"popup"});
  command.page_use = PageUse::kAct;
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    Act(services, call, reply,
        [popup = call.parameters["popup"], reply](SessionActions& actions) {
          actions.RefusePopup(popup, [reply](const CloseResult& closed) {
            reply(closed.known ? Succeeded(Json::object()) : UnknownPopup());
          });
        });
  };
  return command;
}

}  // namespace

void RegisterPopupCommands(CommandRegistry& registry,
                           const SessionServices& services) {
  if (registry.Register(AcceptCommand(services)) ||
      registry.Register(RefuseCommand(services))) {
    std::abort();
  }
}

}  // namespace t1000
