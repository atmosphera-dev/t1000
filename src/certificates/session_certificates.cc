// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "certificates/session_certificates.h"

#include <algorithm>
#include <charconv>
#include <string_view>

#include "session/periods.h"

namespace t1000 {
namespace {

bool IsSameCertificate(const CertificateQuestion& a,
                       const CertificateQuestion& b) {
  return a.host == b.host && a.port == b.port && a.address == b.address &&
         a.fingerprint == b.fingerprint;
}

std::string NamesOf(const std::set<CertificateProblem>& problems) {
  std::string names;
  for (const CertificateProblem problem : problems) {
    names += (names.empty() ? "" : ", ") + std::string(NameOf(problem));
  }
  return names;
}

std::map<std::string, std::string> DescribeSite(
    const CertificateQuestion& question) {
  return {{"host", question.host},
          {"port", std::to_string(question.port)},
          {"address", question.address},
          {"fingerprint", question.fingerprint},
          {"problems", NamesOf(question.problems)}};
}

}  // namespace

const char* NameOf(CertificateProblem problem) {
  switch (problem) {
    case CertificateProblem::kUnknownIssuer:
      return "unknown-issuer";
    case CertificateProblem::kOtherName:
      return "other-name";
    case CertificateProblem::kOutOfDate:
      return "out-of-date";
    case CertificateProblem::kRevoked:
      return "revoked";
    case CertificateProblem::kWeak:
      return "weak";
    case CertificateProblem::kInvalid:
      return "invalid";
    case CertificateProblem::kIntercepted:
      return "intercepted";
    case CertificateProblem::kNotPinned:
      return "not-pinned";
    case CertificateProblem::kOther:
      return "other";
  }
  return "other";
}

bool CanStillAccept(const RefusedCertificate& refused) {
  return refused.refusal != CertificateRefusal::kNobodyMay &&
         refused.refusal != CertificateRefusal::kUnknownAddress;
}

std::optional<std::pair<std::string, int>> SiteWithCertificate(
    const std::string& url) {
  constexpr std::string_view kScheme = "https://";
  if (!url.starts_with(kScheme)) {
    return std::nullopt;
  }
  std::string_view site = std::string_view(url).substr(kScheme.size());
  site = site.substr(0, site.find_first_of("/?#"));
  if (const size_t user = site.rfind('@'); user != std::string_view::npos) {
    site.remove_prefix(user + 1);
  }
  int port = 443;
  const size_t colon = site.rfind(':');
  if (colon != std::string_view::npos && !site.ends_with(']')) {
    const std::string_view digits = site.substr(colon + 1);
    const char* const end = digits.data() + digits.size();
    const auto read = std::from_chars(digits.data(), end, port);
    if (read.ec != std::errc() || read.ptr != end) {
      return std::nullopt;
    }
    site = site.substr(0, colon);
  }
  return std::pair(NormalHost(site), port);
}

SessionCertificates::SessionCertificates(std::vector<CertificateRule> rules,
                                         std::function<void(PageNotice)> tell)
    : rules_(std::move(rules)), tell_(std::move(tell)) {}

CertificateAnswer SessionCertificates::Decide(EngineViewId view,
                                              const std::string& tab,
                                              const CertificateQuestion& asked,
                                              uint64_t period) {
  CertificateQuestion question = asked;
  question.host = NormalHost(question.host);
  std::vector<AcceptedCertificate> accepted;
  for (const auto& [certificate, caller] : accepted_) {
    accepted.push_back(certificate);
  }
  const CertificateDecision decision =
      DecideAboutCertificate(question, rules_, accepted);
  if (!decision.refusal) {
    AcceptedSite site{decision.rule, {}};
    if (site.rule.empty()) {
      const AcceptedCertificate same{question.host, question.port,
                                     question.address, question.fingerprint};
      site.caller =
          std::find_if(accepted_.begin(), accepted_.end(),
                       [&](const auto& each) { return each.first == same; })
              ->second;
    }
    TellAccepted(tab, question, site, period);
    return CertificateAnswer::kAccept;
  }
  const RefusedCertificate refused{question, *decision.refusal, period};
  Remember(refused);
  if (question.is_page) {
    return CertificateAnswer::kRefuseAll;
  }
  Resources& resources = resources_[view];
  if (resources.document != question.document) {
    resources = {question.document, {}};
  }
  const bool is_known =
      std::any_of(resources.refused.begin(), resources.refused.end(),
                  [&](const RefusedCertificate& other) {
                    return IsSameCertificate(other.question, question);
                  });
  if (!is_known) {
    resources.refused.push_back(refused);
    TellRefused(tab, refused, period);
  }
  return resources.refused.size() < kMostForDocument
             ? CertificateAnswer::kRefuse
             : CertificateAnswer::kRefuseAll;
}

std::optional<RefusedCertificate> SessionCertificates::LoadFailed(
    EngineViewId,
    const std::string& tab,
    uint64_t document,
    const std::string& url,
    uint64_t period) {
  // Two tabs on their way to the same site share one question, which names only
  // one of them. So the site counts if no question names this document.
  const auto newest = [this](const auto& is_it) {
    return std::find_if(refused_.rbegin(), refused_.rend(), is_it);
  };
  auto found = newest([&](const RefusedCertificate& each) {
    return document != 0 && each.question.is_page &&
           each.question.document == document;
  });
  if (found == refused_.rend()) {
    const auto site = SiteWithCertificate(url);
    found = newest([&](const RefusedCertificate& each) {
      return site && Site(each.question.host, each.question.port) == *site;
    });
  }
  if (found == refused_.rend()) {
    return std::nullopt;
  }
  TellRefused(tab, *found, period);
  return *found;
}

std::optional<AcceptCertificateError> SessionCertificates::Accept(
    const Caller& caller,
    const std::string& host,
    int port,
    const std::string& fingerprint,
    uint64_t period) {
  const auto wanted = NormalFingerprint(fingerprint);
  std::vector<RefusedCertificate> found;
  for (const RefusedCertificate& refused : refused_) {
    const CertificateQuestion& question = refused.question;
    if (wanted && question.host == NormalHost(host) && question.port == port &&
        question.fingerprint == *wanted &&
        MayFind(caller, {refused.period, refused.period})) {
      found.push_back(refused);
    }
  }
  if (found.empty()) {
    return AcceptCertificateError::kUnknown;
  }
  std::erase_if(found, [](const auto& each) { return !CanStillAccept(each); });
  if (found.empty()) {
    // The newest one says why.
    const auto last = std::find_if(
        refused_.rbegin(), refused_.rend(), [&](const auto& refused) {
          return refused.question.host == NormalHost(host) &&
                 refused.question.port == port &&
                 refused.question.fingerprint == *wanted;
        });
    return last->refusal == CertificateRefusal::kUnknownAddress
               ? AcceptCertificateError::kUnknownAddress
               : AcceptCertificateError::kNobodyMay;
  }
  for (const RefusedCertificate& refused : found) {
    const CertificateQuestion& question = refused.question;
    accepted_.emplace_back(
        AcceptedCertificate{question.host, question.port, question.address,
                            question.fingerprint},
        caller);
    std::erase_if(refused_, [&](const RefusedCertificate& other) {
      return IsSameCertificate(other.question, question);
    });
  }
  // What was from under a blindfold stays private.
  TellAccepted(
      "", found.back().question, {"", caller},
      PeriodToTell({found.back().period, found.back().period}, period));
  return std::nullopt;
}

std::optional<AcceptedSite> SessionCertificates::AcceptedAt(
    const std::string& url) const {
  const auto site = SiteWithCertificate(url);
  const auto found = site ? sites_.find(*site) : sites_.end();
  return found == sites_.end() ? std::nullopt
                               : std::optional(found->second.site);
}

std::vector<RefusedCertificate> SessionCertificates::RefusedIn(
    EngineViewId view,
    uint64_t document) const {
  const auto found = resources_.find(view);
  return found != resources_.end() && document != 0 &&
                 found->second.document == document
             ? found->second.refused
             : std::vector<RefusedCertificate>();
}

void SessionCertificates::Remember(RefusedCertificate refused) {
  std::erase_if(refused_, [&](const RefusedCertificate& other) {
    if (!IsSameCertificate(other.question, refused.question)) {
      return false;
    }
    if (!IsBlindfolded(other.period)) {
      refused.period = other.period;  // Agents know of it already.
    }
    return true;
  });
  if (refused_.size() >= kMostRefused) {
    // Pages that somebody went to stay longest.
    const auto resource = std::find_if(
        refused_.begin(), refused_.end(),
        [](const RefusedCertificate& each) { return !each.question.is_page; });
    refused_.erase(resource == refused_.end() ? refused_.begin() : resource);
  }
  refused_.push_back(std::move(refused));
}

void SessionCertificates::TellAccepted(const std::string& tab,
                                       const CertificateQuestion& question,
                                       const AcceptedSite& site,
                                       uint64_t period) {
  Accepted& known = sites_[{question.host, question.port}];
  const bool is_new = known.site != site;
  known.site = site;
  // Agents hear of it when they may, if it was hidden from them before.
  if (!is_new && (known.told_agents || IsBlindfolded(period))) {
    return;
  }
  known.told_agents = !IsBlindfolded(period);
  std::map<std::string, std::string> details = DescribeSite(question);
  if (site.rule.empty()) {
    details["by"] = site.caller.label;
    details["by_kind"] =
        site.caller.kind == CallerKind::kPerson ? "person" : "agent";
  } else {
    details["rule"] = site.rule;
  }
  tell_({"certificate.accepted", tab, std::move(details), period});
}

void SessionCertificates::TellRefused(const std::string& tab,
                                      const RefusedCertificate& refused,
                                      uint64_t period) {
  std::map<std::string, std::string> details = DescribeSite(refused.question);
  details["for"] = refused.question.is_page ? "page" : "resource";
  details["can_accept"] = CanStillAccept(refused) ? "yes" : "no";
  if (IsPublicNameAtLocalAddress(refused.question)) {
    details["warning"] = "public name at a local address";
  }
  tell_({"certificate.refused", tab, std::move(details), period});
}

}  // namespace t1000
