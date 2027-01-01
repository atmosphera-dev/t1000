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

Json KeyJson(const CertificateKey& key) {
  return {{"scheme", key.scheme},
          {"host", key.host},
          {"port", key.port},
          {"address", key.address},
          {"fingerprint", key.fingerprint}};
}

Json RefusedJson(const RefusedCertificate& refused) {
  Json described = KeyJson(KeyOf(refused.question));
  described["problems"] = ProblemsJson(refused.question);
  described["can_accept"] = CanStillAccept(refused);
  if (CanStillAccept(refused) && refused.only_people) {
    described["only_people"] = true;
  }
  described["public_name_at_local_address"] =
      IsPublicNameAtLocalAddress(refused.question);
  return described;
}

// The one that |parameters| name, or nothing if there can be no such thing.
std::optional<CertificateKey> ReadKey(const Json& parameters) {
  const uint64_t port = parameters["port"];
  const auto fingerprint =
      NormalFingerprint(parameters["fingerprint"].get<std::string>());
  if (port > UINT16_MAX || !fingerprint) {
    return std::nullopt;
  }
  return CertificateKey{parameters.value("scheme", "https"),
                        NormalHost(parameters["host"].get<std::string>()),
                        static_cast<int>(port), parameters["address"],
                        *fingerprint};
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

constexpr char kOnlyPeople[] =
    " A rule names another certificate for this site, so only a person can "
    "accept this one. Ask the user, or a person with help.ask.";

CommandResult DescribeAcceptError(AcceptCertificateError error) {
  switch (error) {
    case AcceptCertificateError::kNoSession:
      return SessionNotOpen();
    case AcceptCertificateError::kUnknown:
      return Failed("unknown-certificate",
                    "No such certificate was refused at this place in this "
                    "session. Go to the site first; the error then has its "
                    "host, port, address and fingerprint.");
    case AcceptCertificateError::kNobodyMay:
      return Failed("cannot-accept",
                    std::string("The site stays closed.") +
                        WhyRefused(CertificateRefusal::kNobodyMay));
    case AcceptCertificateError::kUnknownAddress:
      return Failed("cannot-accept",
                    std::string("The site stays closed.") +
                        WhyRefused(CertificateRefusal::kUnknownAddress));
    case AcceptCertificateError::kOnlyPeople:
      return Failed("only-people",
                    std::string("The site stays closed.") + kOnlyPeople);
  }
  std::abort();
}

CommandDefinition AcceptCertificateCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "certificate.accept";
  command.description =
      "Accepts a refused page/resource certificate for this session, exactly "
      "at this address; returns what was accepted. Only if you know why, like "
      "a local device; never bypass a public site's warning. Then tab.goto "
      "or tab.reload.";
  Json scheme =
      TextProperty("From refusal. Default: https; wss for WebSockets.");
  scheme["enum"] = {"https", "wss"};
  command.schema = ObjectSchema(
      {{"session", SessionProperty()},
       {"scheme", std::move(scheme)},
       {"host", TextProperty("From the refusal error/event.")},
       {"port", NumberProperty("From the same refusal.")},
       {"address", TextProperty("Resolved address, from the same refusal.")},
       {"fingerprint", TextProperty("From the same refusal.")}},
      {"session", "host", "port", "address", "fingerprint"});
  command.page_use = PageUse::kAct;
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    Act(services, call, reply,
        [caller = call.caller, session = call.session,
         parameters = call.parameters, reply](SessionActions& actions) {
          const auto key = ReadKey(parameters);
          const auto error =
              key ? actions.AcceptCertificate(session, caller, *key)
                  : std::optional(AcceptCertificateError::kUnknown);
          reply(error ? DescribeAcceptError(*error)
                      : Succeeded({{"accepted", KeyJson(*key)}}));
        });
  };
  return command;
}

}  // namespace

CommandResult DescribeRefusedCertificate(
    int status,
    const std::optional<RefusedCertificate>& known) {
  if (!known) {
    return Failed("certificate-refused",
                  "The page did not load, because the browser does not trust "
                  "the certificate of the site. More is not known, because "
                  "another tab was on its way there as well. Go there again to "
                  "get the details.",
                  {{"status", status}});
  }
  const RefusedCertificate& refused = *known;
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
  if (CanStillAccept(refused) && refused.only_people) {
    text += kOnlyPeople;
  } else if (CanStillAccept(refused)) {
    text +=
        " If you know that this is the right site, call certificate.accept "
        "with the host, port, address and fingerprint in the details, then "
        "load the page again.";
  }
  Json details = RefusedJson(refused);
  details["status"] = status;
  return Failed("certificate-refused", std::move(text), std::move(details));
}

void AddPageCertificate(const std::optional<PageCertificate>& certificate,
                        bool is_person,
                        Json& described) {
  if (!certificate || (certificate->is_private && !is_person)) {
    return;
  }
  described["certificate"] = "accepted";
  if (!certificate->acceptance) {
    return;
  }
  const Acceptance& acceptance = *certificate->acceptance;
  described["certificate_by"] =
      !acceptance.rule.empty()
          ? Json{{"rule", acceptance.rule}}
          : Json{{"by", acceptance.caller.label},
                 {"by_kind", acceptance.caller.kind == CallerKind::kPerson
                                 ? "person"
                                 : "agent"}};
}

bool AddCertificates(const TabInfo& tab,
                     bool shows_page_url,
                     bool is_person,
                     Json& described) {
  if (shows_page_url) {
    AddPageCertificate(tab.certificate, is_person, described);
  }
  bool has_private = tab.certificate && tab.certificate->is_private;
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
