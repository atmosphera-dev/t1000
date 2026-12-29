// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CERTIFICATES_RULES_H_
#define T1000_CERTIFICATES_RULES_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/certificates.h"

namespace t1000 {

// Which certificates to accept although the browser does not trust them.

enum class AddressScope { kThisMachine, kLocalNetwork, kAny };

// A site has to have the name and be at such an address, both: somebody can
// point a public name at an address in the local network, and a local name at
// one outside.
struct CertificateRule {
  // A host, or "*." and what the host has to end with. See NormalRuleName().
  std::string name;
  AddressScope addresses = AddressScope::kThisMachine;
  std::string fingerprint;  // See NormalFingerprint(). "": any.

  bool operator==(const CertificateRule&) const = default;
};

// Development servers on this machine, and *.home in the local network.
std::vector<CertificateRule> DefaultCertificateRules();

// |name| as a rule has it, or nothing if it is not a name for one. "*" alone is
// none: no rule accepts everything.
std::optional<std::string> NormalRuleName(std::string_view name);
// The form of CertificateQuestion::host: lower case, without a dot at the end,
// and IPv6 in brackets.
std::string NormalHost(std::string_view host);
// SHA-256 in lower case hex. Takes colons and capitals too, as other programs
// write it. Nothing if it is something else.
std::optional<std::string> NormalFingerprint(std::string_view fingerprint);

// Both in their normal form.
bool MatchesName(const std::string& rule_name, const std::string& host);

// One certificate at one place. Whatever is accepted, refused or told is about
// exactly this.
struct CertificateKey {
  std::string scheme;
  std::string host;  // As NormalHost() has it.
  int port = 0;
  std::string address;
  std::string fingerprint;

  bool operator==(const CertificateKey&) const = default;
};

CertificateKey KeyOf(const CertificateQuestion& question);

enum class CertificateRefusal {
  kNobodyMay,         // The browser lets nobody accept it.
  kUnknownAddress,    // Nobody knows where it is, so no address can match.
  kNoRule,            // Nothing is said about this name.
  kOtherAddress,      // It is accepted only at other addresses.
  kOtherFingerprint,  // Another certificate is accepted for it, not this one.
};

struct CertificateDecision {
  std::optional<CertificateRefusal> refusal;  // Nothing: it is accepted.
  // The name in the rule that accepts it. "" if it was accepted by a call.
  std::string rule;
  // It is refused, and a rule names another certificate for this site. Whoever
  // wrote that has decided, so only a person may accept this one.
  bool only_people = false;

  bool operator==(const CertificateDecision&) const = default;
};

// If a rule for this name has a fingerprint, those without one do not count
// for it: whoever names a certificate wants no other. |accepted| counts more.
CertificateDecision DecideAboutCertificate(
    const CertificateQuestion& question,
    const std::vector<CertificateRule>& rules,
    const std::vector<CertificateKey>& accepted);

// A name that anybody can register leads to this machine or the local network.
// That is a warning sign: somebody may want a page to reach something there.
bool IsPublicNameAtLocalAddress(const CertificateQuestion& question);

}  // namespace t1000

#endif  // T1000_CERTIFICATES_RULES_H_
