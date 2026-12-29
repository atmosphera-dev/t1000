// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "certificates/rules.h"

#include <algorithm>
#include <array>

#include "certificates/addresses.h"

namespace t1000 {
namespace {

char LowerCase(char letter) {
  return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a')
                                        : letter;
}

bool IsHex(char letter) {
  return (letter >= '0' && letter <= '9') || (letter >= 'a' && letter <= 'f');
}

// Of labels as browsers write them: other alphabets have become "xn--".
bool IsHostName(std::string_view host) {
  if (host.empty() || host.front() == '.' || host.back() == '.' ||
      host.find("..") != std::string_view::npos) {
    return false;
  }
  return std::all_of(host.begin(), host.end(), [](char letter) {
    return (letter >= 'a' && letter <= 'z') ||
           (letter >= '0' && letter <= '9') || letter == '-' || letter == '_' ||
           letter == '.';
  });
}

bool Allows(AddressScope scope, AddressPlace place) {
  switch (scope) {
    case AddressScope::kThisMachine:
      return place == AddressPlace::kThisMachine;
    case AddressScope::kLocalNetwork:
      return place == AddressPlace::kLocalNetwork;
    case AddressScope::kAny:
      return place != AddressPlace::kUnknown;
  }
  return false;
}

// Names that nobody can register for the whole world.
bool IsLocalName(const std::string& host) {
  constexpr std::array kEndings = {
      ".corp",     ".example", ".home",  ".home.arpa", ".internal",  ".invalid",
      ".intranet", ".lan",     ".local", ".private",   ".localhost", ".test"};
  return host.find('.') == std::string::npos || ParseIpAddress(host) ||
         std::any_of(kEndings.begin(), kEndings.end(), [&](const char* ending) {
           return host.ends_with(ending);
         });
}

CertificateDecision Refuse(CertificateRefusal refusal) {
  return {refusal, ""};
}

// Whether |rules| name certificates for |host|, and not this one.
bool WantsAnother(const std::string& fingerprint,
                  const std::string& host,
                  const std::vector<CertificateRule>& rules) {
  bool wants_one = false;
  for (const CertificateRule& rule : rules) {
    if (!rule.fingerprint.empty() && MatchesName(rule.name, host)) {
      if (rule.fingerprint == fingerprint) {
        return false;
      }
      wants_one = true;
    }
  }
  return wants_one;
}

CertificateDecision AskRules(const CertificateQuestion& question,
                             const std::string& host,
                             AddressPlace place,
                             const std::vector<CertificateRule>& rules) {
  std::vector<const CertificateRule*> named;
  bool has_fingerprint = false;
  for (const CertificateRule& rule : rules) {
    if (MatchesName(rule.name, host)) {
      named.push_back(&rule);
      has_fingerprint |= !rule.fingerprint.empty();
    }
  }
  if (named.empty()) {
    return Refuse(CertificateRefusal::kNoRule);
  }
  bool is_there = false;
  for (const CertificateRule* const rule : named) {
    if (!Allows(rule->addresses, place)) {
      continue;
    }
    is_there = true;
    if (rule->fingerprint == (has_fingerprint ? question.fingerprint : "")) {
      return {std::nullopt, rule->name};
    }
  }
  return Refuse(is_there ? CertificateRefusal::kOtherFingerprint
                         : CertificateRefusal::kOtherAddress);
}

}  // namespace

std::vector<CertificateRule> DefaultCertificateRules() {
  return {{"localhost", AddressScope::kThisMachine, ""},
          {"*.localhost", AddressScope::kThisMachine, ""},
          {"*.test", AddressScope::kThisMachine, ""},
          {"127.0.0.1", AddressScope::kThisMachine, ""},
          {"[::1]", AddressScope::kThisMachine, ""},
          {"*.home", AddressScope::kLocalNetwork, ""}};
}

std::string NormalHost(std::string_view host) {
  std::string normal(host);
  std::transform(normal.begin(), normal.end(), normal.begin(), LowerCase);
  if (normal.ends_with('.')) {
    normal.pop_back();
  }
  if (normal.find(':') != std::string::npos && !normal.starts_with('[')) {
    normal = "[" + normal + "]";
  }
  return normal;
}

std::optional<std::string> NormalRuleName(std::string_view name) {
  const std::string normal = NormalHost(name);
  const bool is_ending = normal.starts_with("*.");
  if (ParseIpAddress(normal) ||
      IsHostName(std::string_view(normal).substr(is_ending ? 2 : 0))) {
    return normal;
  }
  return std::nullopt;
}

std::optional<std::string> NormalFingerprint(std::string_view fingerprint) {
  std::string normal;
  for (const char letter : fingerprint) {
    if (letter != ':') {
      normal += LowerCase(letter);
    }
  }
  return normal.size() == 64 && std::all_of(normal.begin(), normal.end(), IsHex)
             ? std::optional(normal)
             : std::nullopt;
}

bool MatchesName(const std::string& rule_name, const std::string& host) {
  if (rule_name.starts_with("*.")) {
    const std::string_view ending = std::string_view(rule_name).substr(1);
    return host.size() > ending.size() && host.ends_with(ending);
  }
  const auto address = ParseIpAddress(rule_name);
  return address ? address == ParseIpAddress(host) : rule_name == host;
}

CertificateKey KeyOf(const CertificateQuestion& question) {
  return {question.scheme, NormalHost(question.host), question.port,
          question.address, question.fingerprint};
}

CertificateDecision DecideAboutCertificate(
    const CertificateQuestion& question,
    const std::vector<CertificateRule>& rules,
    const std::vector<CertificateKey>& accepted) {
  // Without a certificate there is nothing to accept either.
  if (!question.can_accept || question.fingerprint.empty()) {
    return Refuse(CertificateRefusal::kNobodyMay);
  }
  const AddressPlace place = PlaceOf(question.address);
  if (place == AddressPlace::kUnknown) {
    return Refuse(CertificateRefusal::kUnknownAddress);
  }
  const CertificateKey asked = KeyOf(question);
  if (std::find(accepted.begin(), accepted.end(), asked) != accepted.end()) {
    return {};
  }
  CertificateDecision decision = AskRules(question, asked.host, place, rules);
  decision.only_people = WantsAnother(question.fingerprint, asked.host, rules);
  if (decision.refusal == CertificateRefusal::kNoRule) {
    for (const CertificateKey& known : accepted) {
      if (known.scheme == asked.scheme && known.host == asked.host &&
          known.port == asked.port) {
        return Refuse(known.fingerprint == question.fingerprint
                          ? CertificateRefusal::kOtherAddress
                          : CertificateRefusal::kOtherFingerprint);
      }
    }
  }
  return decision;
}

bool IsPublicNameAtLocalAddress(const CertificateQuestion& question) {
  const AddressPlace place = PlaceOf(question.address);
  return (place == AddressPlace::kThisMachine ||
          place == AddressPlace::kLocalNetwork) &&
         !IsLocalName(NormalHost(question.host));
}

}  // namespace t1000
