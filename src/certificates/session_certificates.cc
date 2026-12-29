// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "certificates/session_certificates.h"

#include <algorithm>
#include <charconv>
#include <iterator>
#include <string_view>

#include "session/periods.h"

namespace t1000 {
namespace {

bool IsAbout(const RefusedCertificate& refused, const CertificateKey& key) {
  return KeyOf(refused.question) == key;
}

// Without the oldest one if there are too many.
template <typename Item>
void PushBack(std::vector<Item>& items, Item item) {
  if (items.size() >= SessionCertificates::kMostAccepted) {
    items.erase(items.begin());
  }
  items.push_back(std::move(item));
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
  return {{"scheme", question.scheme},
          {"host", question.host},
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

Acceptance SessionCertificates::AcceptanceOf(
    const CertificateDecision& decision,
    const CertificateKey& key) const {
  if (!decision.rule.empty()) {
    return {decision.rule, {}, 0};
  }
  return std::find_if(accepted_.begin(), accepted_.end(),
                      [&](const Granted& each) { return each.key == key; })
      ->acceptance;
}

SessionCertificates::View& SessionCertificates::LoadOf(EngineViewId id,
                                                       uint64_t document) {
  View& view = views_[id];
  if (view.load != document) {
    view.load = document;
    view.used.clear();
    view.refused.reset();
  }
  return view;
}

CertificateAnswer SessionCertificates::Decide(EngineViewId id,
                                              const std::string& tab,
                                              const CertificateQuestion& asked,
                                              uint64_t period) {
  CertificateQuestion question = asked;
  question.host = NormalHost(question.host);
  const CertificateKey key = KeyOf(question);
  std::vector<CertificateKey> accepted;
  for (const Granted& each : accepted_) {
    accepted.push_back(each.key);
  }
  const CertificateDecision decision =
      DecideAboutCertificate(question, rules_, accepted);
  if (!decision.refusal) {
    const Granted granted{key, AcceptanceOf(decision, key)};
    std::erase_if(granted_,
                  [&](const Granted& each) { return each.key == key; });
    PushBack(granted_, granted);
    if (question.is_page) {
      LoadOf(id, question.document).used.push_back(granted);
    }
    TellAccepted(tab, question, granted.acceptance, period);
    return CertificateAnswer::kAccept;
  }
  const RefusedCertificate refused{question, *decision.refusal, period,
                                   decision.only_people};
  Remember(refused);
  if (question.is_page) {
    LoadOf(id, question.document).refused = refused;
    return CertificateAnswer::kRefuseAll;
  }
  View& view = views_[id];
  if (view.page != question.document) {
    view.page = question.document;
    view.resources.clear();
  }
  if (std::none_of(view.resources.begin(), view.resources.end(),
                   [&](const auto& other) { return IsAbout(other, key); })) {
    view.resources.push_back(refused);
    TellRefused(tab, refused, 0, period);
  }
  return view.resources.size() < kMostForDocument
             ? CertificateAnswer::kRefuse
             : CertificateAnswer::kRefuseAll;
}

std::optional<RefusedCertificate> SessionCertificates::LoadFailed(
    EngineViewId id,
    const std::string& tab,
    uint64_t document,
    uint64_t load,
    uint64_t period) {
  const auto view = views_.find(id);
  if (document == 0 || view == views_.end() || view->second.load != document ||
      !view->second.refused) {
    return std::nullopt;
  }
  const RefusedCertificate& refused = *view->second.refused;
  TellRefused(tab, refused, load,
              PeriodToTell({refused.period, refused.period}, period));
  return refused;
}

std::optional<AcceptCertificateError> SessionCertificates::Accept(
    const Caller& caller,
    const CertificateKey& wanted,
    uint64_t period) {
  CertificateKey key = wanted;
  key.host = NormalHost(wanted.host);
  key.fingerprint = NormalFingerprint(wanted.fingerprint).value_or("");
  const auto found = std::find_if(
      refused_.begin(), refused_.end(), [&](const RefusedCertificate& each) {
        return IsAbout(each, key) &&
               MayFind(caller, {each.period, each.period});
      });
  if (found == refused_.end()) {
    return AcceptCertificateError::kUnknown;
  }
  if (!CanStillAccept(*found)) {
    return found->refusal == CertificateRefusal::kUnknownAddress
               ? AcceptCertificateError::kUnknownAddress
               : AcceptCertificateError::kNobodyMay;
  }
  if (found->only_people && caller.kind != CallerKind::kPerson) {
    return AcceptCertificateError::kOnlyPeople;
  }
  const RefusedCertificate refused = *found;
  refused_.erase(found);
  // What was from under a blindfold stays private.
  const Acceptance acceptance{
      "", caller, PeriodToTell({refused.period, refused.period}, period)};
  accepted_.push_back({key, acceptance});
  TellAccepted("", refused.question, acceptance, period);
  return std::nullopt;
}

std::optional<PageCertificate> SessionCertificates::UsedBy(
    EngineViewId id,
    uint64_t document,
    const std::string& url) const {
  const auto site = SiteWithCertificate(url);
  if (!site) {
    return std::nullopt;
  }
  // The engine does not look at the scheme once something is accepted.
  const auto is_there = [&](const Granted& each) {
    return each.key.host == site->first && each.key.port == site->second;
  };
  const auto describe = [](const Acceptance& acceptance) {
    return PageCertificate{acceptance, IsBlindfolded(acceptance.period)};
  };
  const auto view = views_.find(id);
  if (view != views_.end() &&
      (document == 0 || view->second.load == document)) {
    const std::vector<Granted>& used = view->second.used;
    const auto own = std::find_if(used.rbegin(), used.rend(), is_there);
    if (own != used.rend()) {
      return describe(own->acceptance);
    }
    if (view->second.refused) {
      return std::nullopt;
    }
  }
  std::optional<PageCertificate> found;
  for (const Granted& each : granted_) {
    if (!is_there(each)) {
      continue;
    }
    const PageCertificate one = describe(each.acceptance);
    if (!found) {
      found = one;
    } else if (*found != one) {
      found =
          PageCertificate{std::nullopt, found->is_private || one.is_private};
    }
  }
  return found;
}

std::vector<RefusedCertificate> SessionCertificates::RefusedIn(
    EngineViewId id,
    uint64_t document) const {
  const auto view = views_.find(id);
  return view != views_.end() && document != 0 && view->second.page == document
             ? view->second.resources
             : std::vector<RefusedCertificate>();
}

void CertificateOfPage::PageIs(const SessionCertificates& certificates,
                               EngineViewId view,
                               uint64_t document,
                               const std::string& url) {
  const auto site = SiteWithCertificate(url);
  if (site == site_ && (document == document_ || document == 0)) {
    return;
  }
  site_ = site;
  document_ = document;
  certificate_ = certificates.UsedBy(view, document, url);
}

void CertificateOfPage::GoOnAs(uint64_t document) {
  if (document != 0 && document_ != 0) {
    document_ = document;
  }
}

void SessionCertificates::Remember(RefusedCertificate refused) {
  std::erase_if(refused_, [&](const RefusedCertificate& other) {
    if (!IsAbout(other, KeyOf(refused.question))) {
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
                                       const Acceptance& acceptance,
                                       uint64_t now) {
  const uint64_t period =
      IsBlindfolded(acceptance.period) ? acceptance.period : now;
  const CertificateKey key = KeyOf(question);
  auto known = std::find_if(told_.begin(), told_.end(), [&](const Told& each) {
    return each.key == key && each.acceptance == acceptance;
  });
  // Agents hear of it when they may, if it was hidden from them before.
  if (known != told_.end() && (known->agents || IsBlindfolded(period))) {
    return;
  }
  if (known == told_.end()) {
    PushBack(told_, {key, acceptance, false});
    known = std::prev(told_.end());
  }
  known->agents = !IsBlindfolded(period);
  std::map<std::string, std::string> details = DescribeSite(question);
  if (acceptance.rule.empty()) {
    details["by"] = acceptance.caller.label;
    details["by_kind"] =
        acceptance.caller.kind == CallerKind::kPerson ? "person" : "agent";
  } else {
    details["rule"] = acceptance.rule;
  }
  tell_({"certificate.accepted", tab, std::move(details), period});
}

void SessionCertificates::TellRefused(const std::string& tab,
                                      const RefusedCertificate& refused,
                                      uint64_t load,
                                      uint64_t period) {
  std::map<std::string, std::string> details = DescribeSite(refused.question);
  details["for"] = refused.question.is_page ? "page" : "resource";
  details["can_accept"] = !CanStillAccept(refused) ? "no"
                          : refused.only_people    ? "only-people"
                                                   : "yes";
  if (IsPublicNameAtLocalAddress(refused.question)) {
    details["warning"] = "public name at a local address";
  }
  tell_({"certificate.refused", tab, std::move(details), period, load});
}

}  // namespace t1000
