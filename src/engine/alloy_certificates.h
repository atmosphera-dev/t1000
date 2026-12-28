// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_ALLOY_CERTIFICATES_H_
#define T1000_ENGINE_ALLOY_CERTIFICATES_H_

#include <cstdint>
#include <functional>
#include <set>

#include "engine/certificates.h"
#include "include/alloy/alloy_guest_certificates.h"

namespace t1000 {

// |status| has the bits of cef_cert_status_t. |error| can say what those do
// not.
std::set<CertificateProblem> ReadCertificateProblems(uint32_t status,
                                                     int error);

// Answers one question, from any thread. If all copies of it are gone, Alloy
// refuses the certificate.
using AnswerCertificate = std::function<void(CertificateAnswer)>;

// For AlloyGuestSession::SetCertificateHandler(). |ask| gets Alloy's ID of the
// view, on the session's own thread, and must not block.
CefRefPtr<AlloyGuestCertificateHandler> MakeCertificateHandler(
    std::function<void(uint64_t view,
                       const CertificateQuestion& question,
                       const AnswerCertificate& answer)> ask);

}  // namespace t1000

#endif  // T1000_ENGINE_ALLOY_CERTIFICATES_H_
