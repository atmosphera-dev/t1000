// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/certificate_commands.h"

#include <cstdint>
#include <cstdlib>
#include <utility>

#include "commands/acting.h"
#include "commands/schema_parts.h"
#include "commands/session_problems.h"
#include "session/periods.h"

namespace t1000 {
namespace {

const char* TextOf(CertificateProblem problem) {
  switch (problem) {
    case CertificateProblem::kUnknownIssuer:
      return "nobody the browser trusts has issued it";
    case CertificateProblem::kOtherName:
      return "it is for another name";
    case CertificateProblem::kOutOfDate:
      return "it has expired or is not valid yet";
    case CertificateProblem::kRevoked:
      return "it was revoked";
    case CertificateProblem::kWeak:
      return "its key or signature is too weak";
    case CertificateProblem::kInvalid:
      return "it is invalid";
    case CertificateProblem::kIntercepted:
      return "it belongs to somebody known to listen in";
    case CertificateProblem::kNotPinned:
      return "the browser knows that this site has another key";
    case CertificateProblem::kOther:
      return "the browser does not say more";
  }
  std::abort();
}

std::string ProblemsText(const CertificateQuestion& question) {
  std::string text;
  for (const CertificateProblem problem : question.problems) {
    text += (text.empty() ? "" : ", ") + std::string(TextOf(problem));
  }
  return text;
}

Json ProblemsJson(const CertificateQuestion& question) {
  Json names = Json::array();
  for (const CertificateProblem problem : question.problems) {
    names.push_back(NameOf(problem));
  }
  return names;
}

Json RefusedJson(const RefusedCertificate& refused) {
  const CertificateQuestion& question = refused.question;
  return {
      {"host", question.host},
      {"port", question.port},
      {"address", question.address},
      {"fingerprint", question.fingerprint},
      {"problems", ProblemsJson(question)},
      {"can_accept", CanStillAccept(refused)},
      {"public_name_at_local_address", IsPublicNameAtLocalAddress(question)}};
}

const char* WhyRefused(CertificateRefusal refusal) {
  switch (refusal) {
    case CertificateRefusal::kNobodyMay:
      return " Nobody can accept this one: the browser forbids it for this "
             "site or this certificate.";
    case CertificateRefusal::kUnknownAddress:
      return " Nobody can accept it, because the address that the name led to "
             "is not known, as behind a proxy.";
    case CertificateRefusal::kNoRule:
      return "";
    case CertificateRefusal::kOtherAddress:
      return " It is accepted for this name only at another address.";
    case CertificateRefusal::kOtherFingerprint:
      return " Another certificate is accepted for this site, not this one: "
             "somebody may be listening in.";
  }
  std::abort();
}

CommandResult DescribeAcceptError(AcceptCertificateError error) {
  switch (error) {
    case AcceptCertificateError::kNoSession:
      return SessionNotOpen();
    case AcceptCertificateError::kUnknown:
      return Failed("unknown-certificate",
                    "No such certificate was refused in this session. Go to "
                    "the site first; the error then has its host, port and "
                    "fingerprint.");
    case AcceptCertificateError::kNobodyMay:
      return Failed("cannot-accept",
                    std::string("The site stays closed.") +
                        WhyRefused(CertificateRefusal::kNobodyMay));
    case AcceptCertificateError::kUnknownAddress:
      return Failed("cannot-accept",
                    std::string("The site stays closed.") +
                        WhyRefused(CertificateRefusal::kUnknownAddress));
  }
  std::abort();
}

CommandDefinition AcceptCertificateCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "certificate.accept";
  command.description =
      "Accepts a certificate that the browser does not trust, for the rest of "
      "the session, after a page or a part of it was refused for that reason. "
      "Do it only if you know why the site has such a certificate, for example "
      "because it is a device in your own network, and never to get past a "
      "warning on a public site. It counts for this certificate at the address "
      "where it was seen. Then load the page again with tab.goto or "
      "tab.reload.";
  command.schema = ObjectSchema(
      {{"session", SessionProperty()},
       {"host", TextProperty("The host, from the error or the event.")},
       {"port", NumberProperty("The port, from the same place.")},
       {"fingerprint",
        TextProperty("The certificate's fingerprint, from the same place.")}},
      {"session", "host", "port", "fingerprint"});
  command.page_use = PageUse::kAct;
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    Act(services, call, reply,
        [caller = call.caller, session = call.session,
         parameters = call.parameters, reply](SessionActions& actions) {
          const uint64_t port = parameters["port"];
          const auto error =
              port > UINT16_MAX
                  ? std::optional(AcceptCertificateError::kUnknown)
                  : actions.AcceptCertificate(
                        session, caller, parameters["host"],
                        static_cast<int>(port), parameters["fingerprint"]);
          reply(error ? DescribeAcceptError(*error)
                      : Succeeded({{"accepted", true}}));
        });
  };
  return command;
}

}  // namespace

CommandResult DescribeRefusedCertificate(const RefusedCertificate& refused) {
  const CertificateQuestion& question = refused.question;
  const bool warns = IsPublicNameAtLocalAddress(question);
  std::string text =
      "The page did not load, because the browser does not "
      "trust the certificate of " +
      question.host + ": " + ProblemsText(question) + ".";
  if (!question.address.empty()) {
    text += " The name led to the address " + question.address + ".";
  }
  if (warns) {
    text +=
        " Take care: this is a public name, but the address is in the local "
        "network or on this machine. Somebody may have pointed it there.";
  }
  text += WhyRefused(refused.refusal);
  if (CanStillAccept(refused)) {
    text +=
        " If you know that this is the right site, call certificate.accept "
        "with the host, port and fingerprint in the details, then load the "
        "page again.";
  }
  Json details = RefusedJson(refused);
  details["status"] = question.error;
  return Failed("certificate-refused", std::move(text), std::move(details));
}

void AddAcceptedSite(const std::optional<AcceptedSite>& site, Json& described) {
  if (!site) {
    return;
  }
  described["certificate"] = "accepted";
  described["certificate_by"] =
      !site->rule.empty()
          ? Json{{"rule", site->rule}}
          : Json{{"by", site->caller.label},
                 {"by_kind", site->caller.kind == CallerKind::kPerson
                                 ? "person"
                                 : "agent"}};
}

bool AddCertificates(const TabInfo& tab,
                     bool shows_page_url,
                     bool is_person,
                     Json& described) {
  if (shows_page_url) {
    AddAcceptedSite(tab.certificate, described);
  }
  bool has_private = false;
  Json refused = Json::array();
  for (const RefusedCertificate& each : tab.refused_certificates) {
    const bool is_private = IsBlindfolded(each.period);
    has_private |= is_private;
    if (is_person || !is_private) {
      refused.push_back(RefusedJson(each));
    }
  }
  if (!refused.empty()) {
    described["refused_certificates"] = std::move(refused);
  }
  return has_private;
}

void RegisterCertificateCommands(CommandRegistry& registry,
                                 const SessionServices& services) {
  if (registry.Register(AcceptCertificateCommand(services))) {
    std::abort();
  }
}

}  // namespace t1000
