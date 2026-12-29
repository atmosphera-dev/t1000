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
  bool only_people = false;  // See CertificateDecision.
};

// Whether a call can still accept it, and only at the address that was seen.
bool CanStillAccept(const RefusedCertificate& refused);

// Why a certificate counts although the browser does not trust it: a |rule|, or
// somebody's call.
struct Acceptance {
  std::string rule;  // Its name. "" if it was a call.
  Caller caller;     // Whose, if it was one.
  // Of the call. Rules are no secret, so it is 0 for them.
  uint64_t period = 0;

  bool operator==(const Acceptance&) const = default;
};

// What a page was loaded with, if the browser does not trust it.
struct PageCertificate {
  // Nothing if there is more than one acceptance that it can have used.
  std::optional<Acceptance> acceptance;
  // It was accepted under a blindfold. Not for agents.
  bool is_private = false;

  bool operator==(const PageCertificate&) const = default;
};

enum class AcceptCertificateError {
  kNoSession,       // It is not open.
  kUnknown,         // No such certificate was refused in this session.
  kNobodyMay,       // See CertificateRefusal.
  kUnknownAddress,  // Likewise.
  kOnlyPeople,      // See CertificateDecision.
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
  // Hosts that a rule accepts can be invented, too.
  static constexpr size_t kMostAccepted = 1000;

  // |tell| gets the events "certificate.accepted" and "certificate.refused".
  SessionCertificates(std::vector<CertificateRule> rules,
                      std::function<void(PageNotice)> tell);

  // Decides at once, so that no page waits. A refused page is told of only when
  // its load has failed: the browser may still get it without a certificate.
  CertificateAnswer Decide(EngineViewId view,
                           const std::string& tab,
                           const CertificateQuestion& question,
                           uint64_t period);

  // The load of |document| in the view has failed because of a certificate.
  // Returns the one that was refused for it, and tells of it as part of |load|.
  // Nothing if there is none: two tabs on their way to the same place share one
  // question, which names only one of them.
  std::optional<RefusedCertificate> LoadFailed(EngineViewId view,
                                               const std::string& tab,
                                               uint64_t document,
                                               uint64_t load,
                                               uint64_t period);

  // Accepts for the rest of the session what was refused before, and only that.
  // |period| is now.
  std::optional<AcceptCertificateError> Accept(const Caller& caller,
                                               const CertificateKey& key,
                                               uint64_t period);

  // What the page |document| in the view, which has just come from |url|, was
  // loaded with. The engine asks about a certificate once in a session. So
  // without a question of its own the page has used one that was accepted
  // before; or a trusted one, but the engine does not tell that. |document| is
  // 0 if it is not known yet.
  std::optional<PageCertificate> UsedBy(EngineViewId view,
                                        uint64_t document,
                                        const std::string& url) const;

  // What the page |document| in the view wanted from other sites and did not
  // get, the oldest first.
  std::vector<RefusedCertificate> RefusedIn(EngineViewId view,
                                            uint64_t document) const;

  void EndView(EngineViewId view) { views_.erase(view); }

 private:
  // The engine lets everybody in the session use it from now on.
  struct Granted {
    CertificateKey key;
    Acceptance acceptance;
  };

  struct Told {
    CertificateKey key;
    Acceptance acceptance;
    bool agents = false;  // They were told, too.
  };

  // Of the newest load in a view, and of what its page wants.
  struct View {
    uint64_t load = 0;  // The document that it is to become.
    std::vector<Granted> used;
    std::optional<RefusedCertificate> refused;
    uint64_t page = 0;  // The document that wants |resources|.
    std::vector<RefusedCertificate> resources;
  };

  Acceptance AcceptanceOf(const CertificateDecision& decision,
                          const CertificateKey& key) const;
  // Of the view's newest load, which is that of |document|.
  View& LoadOf(EngineViewId view, uint64_t document);
  void Remember(RefusedCertificate refused);
  void TellAccepted(const std::string& tab,
                    const CertificateQuestion& question,
                    const Acceptance& acceptance,
                    uint64_t period);
  void TellRefused(const std::string& tab,
                   const RefusedCertificate& refused,
                   uint64_t load,
                   uint64_t period);

  const std::vector<CertificateRule> rules_;
  const std::function<void(PageNotice)> tell_;
  std::vector<Granted> accepted_;  // By calls, whether used or not.
  std::vector<Granted> granted_;
  std::vector<Told> told_;
  std::vector<RefusedCertificate> refused_;  // The oldest first.
  std::map<EngineViewId, View> views_;
};

// What the page of a tab was loaded with. Settled when the page comes, so that
// nothing else in the session changes it later.
class CertificateOfPage {
 public:
  // The page |document| from |url| is there. |document| is 0 while that is not
  // known.
  void PageIs(const SessionCertificates& certificates,
              EngineViewId view,
              uint64_t document,
              const std::string& url);
  // The same page goes on under another number.
  void GoOnAs(uint64_t document);

  const std::optional<PageCertificate>& Get() const { return certificate_; }

 private:
  uint64_t document_ = 0;
  std::optional<std::pair<std::string, int>> site_;
  std::optional<PageCertificate> certificate_;
};

// For people and for programs, like "unknown-issuer".
const char* NameOf(CertificateProblem problem);

}  // namespace t1000

#endif  // T1000_CERTIFICATES_SESSION_CERTIFICATES_H_
