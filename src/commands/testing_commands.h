// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_TESTING_COMMANDS_H_
#define T1000_COMMANDS_TESTING_COMMANDS_H_

#include "commands/registry.h"
#include "commands/session_services.h"
#include "session/types.h"

namespace t1000 {

// Adds "tab.emulate", "page.run", "page.measure", "element.read",
// "console.read", "network.list" and "network.read", for those who test pages.
void RegisterTestingCommands(CommandRegistry& registry,
                             const SessionServices& services);

// {level, text, at, count}, without what is not known or is usual.
Json MessageJson(const ConsoleMessage& message);
// What "network.list" tells of one. The start of an address that is long.
Json RequestJson(const NetworkRequest& request);

// What these say.
CommandResult DescribeRun(const RunScriptResult& result);
CommandResult DescribeEmulation(const EmulateResult& result,
                                const Emulation& wanted);
CommandResult DescribeMeasures(const MeasurePageResult& result);
CommandResult DescribeElement(const ReadElementResult& result);
CommandResult DescribeConsole(const ReadConsoleResult& result);
CommandResult DescribeRequests(const ListRequestsResult& result);
// Of a body, not more than |characters|.
CommandResult DescribeRequest(const ReadRequestResult& result,
                              RequestPart part,
                              size_t characters);

}  // namespace t1000

#endif  // T1000_COMMANDS_TESTING_COMMANDS_H_
