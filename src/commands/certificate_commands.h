// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_CERTIFICATE_COMMANDS_H_
#define T1000_COMMANDS_CERTIFICATE_COMMANDS_H_

#include <optional>

#include "certificates/session_certificates.h"
#include "commands/command.h"
#include "commands/registry.h"
#include "commands/session_services.h"
#include "session/types.h"

namespace t1000 {

// Adds "certificate.accept".
void RegisterCertificateCommands(CommandRegistry& registry,
                                 const SessionServices& services);

// Why a page did not load: what is wrong with its certificate, where the name
// led, and what the caller can do if they know that all is well.
CommandResult DescribeRefusedCertificate(const RefusedCertificate& refused);

// Adds "certificate" and "certificate_by" for a page whose certificate was
// accepted.
void AddAcceptedSite(const std::optional<AcceptedSite>& site, Json& described);

// Adds what session.list says about the certificates of |tab|, whose address
// |described| may have already: |shows_page_url| if it is that of the page. An
// agent gets nothing from under a blindfold. Returns whether some of it is.
bool AddCertificates(const TabInfo& tab,
                     bool shows_page_url,
                     bool is_person,
                     Json& described);

}  // namespace t1000

#endif  // T1000_COMMANDS_CERTIFICATE_COMMANDS_H_
