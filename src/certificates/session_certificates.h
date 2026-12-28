// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CERTIFICATES_SESSION_CERTIFICATES_H_
#define T1000_CERTIFICATES_SESSION_CERTIFICATES_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "certificates/rules.h"
#include "engine/certificates.h"
#include "engine/page_requests.h"
#include "files/session_files.h"
#include "session/caller.h"

namespace t1000 {

// A certificate that was not accepted.
struct RefusedCertificate {
  CertificateQuestion question;
  CertificateRefusal refusal = CertificateRefusal::kNoRule;
  uint64_t period = 0;  // In which it was asked for, see session/periods.h.
};

// Whether a call can still accept it, and only at the address that was seen.
bool CanStillAccept(const RefusedCertificate& refused);

// Why the certificate of a site counts although the browser does not trust it:
// a |rule|, or somebody's call.
struct AcceptedSite {
  std::string rule;  // Its name. "" if it was a call.
  Caller caller;     // Whose, if it was one.

  bool operator==(const AcceptedSite&) const = default;
};

enum class AcceptCertificateError {
  kNoSession,       // It is not open.
  kUnknown,         // No such certificate was refused in this session.
  kNobodyMay,       // See CertificateRefusal.
  kUnknownAddress,  // Likewise.
};

// The site of a URL whose certificate matters, or nothing for another URL. The
// URL is one of the browser's own, so it is in its normal form.
std::optional<std::pair<std::string, int>> SiteWithCertificate(
    const std::string& url);

// What one session accepts and has refused. Used on the core thread only.
class SessionCertificates {
 public:
  // A page can invent as many hosts as it likes.
  static constexpr size_t kMostForDocument = 20;
  static constexpr size_t kMostRefused = 200;

  // |tell| gets the events "certificate.accepted" and "certificate.refused".
  SessionCertificates(std::vector<CertificateRule> rules,
                      std::function<void(PageNotice)> tell);

  // Decides at once, so that no page waits. A refused page is told of only when
  // its load has failed: the browser may still get it without a certificate.
  CertificateAnswer Decide(EngineViewId view,
                           const std::string& tab,
                           const CertificateQuestion& question,
                           uint64_t period);

  // The load of |document| in the view, on its way to |url|, has failed because
  // of a certificate. Returns the one that was refused, and tells of it.
  std::optional<RefusedCertificate> LoadFailed(EngineViewId view,
                                               const std::string& tab,
                                               uint64_t document,
                                               const std::string& url,
                                               uint64_t period);

  // Accepts for the rest of the session what was refused before, and only that:
  // this certificate at the addresses where it was seen. |period| is now.
  std::optional<AcceptCertificateError> Accept(const Caller& caller,
                                               const std::string& host,
                                               int port,
                                               const std::string& fingerprint,
                                               uint64_t period);

  // Why the page at |url| is there. Nothing if its certificate is trusted, as
  // far as is known: the engine does not tell if that comes later.
  std::optional<AcceptedSite> AcceptedAt(const std::string& url) const;

  // What the page |document| in the view wanted from other sites and did not
  // get, the oldest first.
  std::vector<RefusedCertificate> RefusedIn(EngineViewId view,
                                            uint64_t document) const;

  void EndView(EngineViewId view) { resources_.erase(view); }

 private:
  using Site = std::pair<std::string, int>;  // Host and port.

  struct Accepted {
    AcceptedSite site;
    bool told_agents = false;
  };

  // What the pages of one view did not get. Only the newest one counts.
  struct Resources {
    uint64_t document = 0;
    std::vector<RefusedCertificate> refused;
  };

  void Remember(RefusedCertificate refused);
  void TellAccepted(const std::string& tab,
                    const CertificateQuestion& question,
                    const AcceptedSite& site,
                    uint64_t period);
  void TellRefused(const std::string& tab,
                   const RefusedCertificate& refused,
                   uint64_t period);

  const std::vector<CertificateRule> rules_;
  const std::function<void(PageNotice)> tell_;
  std::vector<std::pair<AcceptedCertificate, Caller>> accepted_;  // By calls.
  std::map<Site, Accepted> sites_;
  std::vector<RefusedCertificate> refused_;  // The oldest first.
  std::map<EngineViewId, Resources> resources_;
};

// For people and for programs, like "unknown-issuer".
const char* NameOf(CertificateProblem problem);

}  // namespace t1000

#endif  // T1000_CERTIFICATES_SESSION_CERTIFICATES_H_
