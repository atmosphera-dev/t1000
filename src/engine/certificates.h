// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_CERTIFICATES_H_
#define T1000_ENGINE_CERTIFICATES_H_

#include <cstdint>
#include <set>
#include <string>

namespace t1000 {

// What is wrong with a certificate.
enum class CertificateProblem {
  kUnknownIssuer,  // Also if the site has issued it itself.
  kOtherName,      // It is for other sites.
  kOutOfDate,      // It has expired, or is not valid yet.
  kRevoked,
  kWeak,  // Its key or signature is too weak.
  kInvalid,
  kIntercepted,  // It belongs to somebody known to listen in.
  kNotPinned,    // The browser knows which key this site has: another one.
  kOther,
};

// The browser does not trust the certificate of a site, and asks. All of it
// comes from the site or the page, so none of it is to be believed.
struct CertificateQuestion {
  std::string scheme;  // "https" or "wss".
  std::string host;    // As in a URL: lower case, IPv6 in brackets.
  int port = 0;
  // Of the connection that showed the certificate, without brackets. "" if that
  // is not known, as behind a proxy.
  std::string address;
  std::string fingerprint;  // SHA-256 in lower case hex. "" without one.
  int error = 0;            // The browser's, a negative number.
  std::set<CertificateProblem> problems;
  // Otherwise the engine has refused it already and only tells.
  bool can_accept = false;
  // The page that needs it, or the one that the view is on its way to.
  uint64_t document = 0;
  // The view itself goes there. Otherwise its page wants something from there.
  bool is_page = false;
};

enum class CertificateAnswer {
  kAccept,  // This certificate at this host, port and address.
  kRefuse,
  // Also everything else that the document waits for or asks later.
  kRefuseAll,
};

// Whether a load has failed because of the site's certificate.
constexpr bool IsCertificateError(int status) {
  constexpr int kPinnedKeyMissing = -150;
  return (status <= -200 && status > -300) || status == kPinnedKeyMissing;
}

}  // namespace t1000

#endif  // T1000_ENGINE_CERTIFICATES_H_
