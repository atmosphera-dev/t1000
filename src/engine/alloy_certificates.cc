// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/alloy_certificates.h"

#include <utility>

#include "include/internal/cef_types.h"

namespace t1000 {
namespace {

using Ask = std::function<
    void(uint64_t, const CertificateQuestion&, const AnswerCertificate&)>;

constexpr std::pair<uint32_t, CertificateProblem> kProblems[] = {
    {CERT_STATUS_COMMON_NAME_INVALID, CertificateProblem::kOtherName},
    {CERT_STATUS_DATE_INVALID, CertificateProblem::kOutOfDate},
    {CERT_STATUS_AUTHORITY_INVALID, CertificateProblem::kUnknownIssuer},
    {CERT_STATUS_NO_REVOCATION_MECHANISM, CertificateProblem::kOther},
    {CERT_STATUS_UNABLE_TO_CHECK_REVOCATION, CertificateProblem::kOther},
    {CERT_STATUS_REVOKED, CertificateProblem::kRevoked},
    {CERT_STATUS_INVALID, CertificateProblem::kInvalid},
    {CERT_STATUS_WEAK_SIGNATURE_ALGORITHM, CertificateProblem::kWeak},
    {CERT_STATUS_NON_UNIQUE_NAME, CertificateProblem::kOther},
    {CERT_STATUS_WEAK_KEY, CertificateProblem::kWeak},
    {CERT_STATUS_PINNED_KEY_MISSING, CertificateProblem::kNotPinned},
    {CERT_STATUS_NAME_CONSTRAINT_VIOLATION, CertificateProblem::kInvalid},
    {CERT_STATUS_VALIDITY_TOO_LONG, CertificateProblem::kInvalid},
};

// Chromium has no public bit for this one.
constexpr int kKnownInterception = -217;

CertificateQuestion ReadQuestion(AlloyGuestCertificateRequest& request) {
  CertificateQuestion question;
  question.scheme = request.GetScheme().ToString();
  question.host = request.GetHost().ToString();
  question.port = request.GetPort();
  question.address = request.GetAddress().ToString();
  question.fingerprint = request.GetFingerprint().ToString();
  question.error = request.GetError();
  question.problems =
      ReadCertificateProblems(request.GetCertStatus(), question.error);
  question.can_accept = request.CanAccept();
  question.document = request.GetDocumentId();
  question.is_page = request.IsMainFrame();
  return question;
}

void Answer(AlloyGuestCertificateRequest& request, CertificateAnswer answer) {
  if (answer == CertificateAnswer::kAccept) {
    request.Accept();
  } else {
    request.Refuse(answer == CertificateAnswer::kRefuseAll);
  }
}

class Handler final : public AlloyGuestCertificateHandler {
 public:
  explicit Handler(Ask ask) : ask_(std::move(ask)) {}
  Handler(const Handler&) = delete;
  Handler& operator=(const Handler&) = delete;

  void OnCertificateRequest(
      CefRefPtr<AlloyGuestSession>,
      CefRefPtr<AlloyGuestCertificateRequest> request) override {
    ask_(request->GetViewId(), ReadQuestion(*request),
         [request](CertificateAnswer answer) { Answer(*request, answer); });
  }
  // Every answer comes at once, and Alloy ignores one that is too late.
  void OnCertificateRequestWithdrawn(CefRefPtr<AlloyGuestSession>,
                                     uint64_t) override {}

 private:
  const Ask ask_;

  IMPLEMENT_REFCOUNTING(Handler);
};

}  // namespace

std::set<CertificateProblem> ReadCertificateProblems(uint32_t status,
                                                     int error) {
  std::set<CertificateProblem> problems;
  for (const auto& [bit, problem] : kProblems) {
    if (status & bit) {
      problems.insert(problem);
    }
  }
  if (error == kKnownInterception) {
    problems.insert(CertificateProblem::kIntercepted);
  }
  if (problems.empty()) {
    problems.insert(CertificateProblem::kOther);
  }
  return problems;
}

CefRefPtr<AlloyGuestCertificateHandler> MakeCertificateHandler(Ask ask) {
  return new Handler(std::move(ask));
}

}  // namespace t1000
