// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "serve/core_commands.h"

#include "commands/caller_commands.h"
#include "commands/certificate_commands.h"
#include "commands/dialog_commands.h"
#include "commands/file_commands.h"
#include "commands/help_commands.h"
#include "commands/input_commands.h"
#include "commands/list_command.h"
#include "commands/page_commands.h"
#include "commands/popup_commands.h"
#include "commands/session_commands.h"
#include "commands/testing_commands.h"
#include "commands/wait_commands.h"

namespace t1000 {

void RegisterCoreCommands(const std::shared_ptr<CommandRegistry>& registry,
                          const SessionServices& services,
                          const std::shared_ptr<EventBus>& events) {
  RegisterListCommand(registry);
  RegisterSessionCommands(registry, services);
  RegisterPageCommands(*registry, services);
  RegisterInputCommands(*registry, services);
  RegisterCertificateCommands(*registry, services);
  RegisterDialogCommands(*registry, services);
  RegisterFileCommands(*registry, services);
  RegisterPopupCommands(*registry, services);
  RegisterTestingCommands(*registry, services);
  RegisterWaitCommands(*registry, services);
  RegisterHelpCommands(*registry, services);
  RegisterCallerCommands(*registry, services, events);
  ForwardJournals(services, events);
  ForwardCursors(*services.manager, services.sharing, events);
  ForwardNews(*services.manager, services.sharing, events);
}

}  // namespace t1000
