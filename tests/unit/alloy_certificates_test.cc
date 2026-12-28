// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/alloy_certificates.h"

#include <gtest/gtest.h>

#include <set>

#include "include/internal/cef_types.h"

namespace t1000 {
namespace {

using Problem = CertificateProblem;

TEST(AlloyCertificatesTest, NamesEveryProblem) {
  EXPECT_EQ(ReadCertificateProblems(CERT_STATUS_AUTHORITY_INVALID |
                                        CERT_STATUS_DATE_INVALID |
                                        CERT_STATUS_COMMON_NAME_INVALID,
                                    ERR_CERT_AUTHORITY_INVALID),
            (std::set<Problem>{Problem::kUnknownIssuer, Problem::kOutOfDate,
                               Problem::kOtherName}));
  EXPECT_EQ(ReadCertificateProblems(CERT_STATUS_REVOKED, ERR_CERT_REVOKED),
            std::set<Problem>{Problem::kRevoked});
  EXPECT_EQ(ReadCertificateProblems(CERT_STATUS_PINNED_KEY_MISSING,
                                    ERR_SSL_PINNED_KEY_NOT_IN_CERT_CHAIN),
            std::set<Problem>{Problem::kNotPinned});
}

TEST(AlloyCertificatesTest, AlwaysNamesOne) {
  EXPECT_EQ(ReadCertificateProblems(0, -299),
            std::set<Problem>{Problem::kOther});
  EXPECT_EQ(ReadCertificateProblems(CERT_STATUS_IS_EV, -217),
            std::set<Problem>{Problem::kIntercepted});
}

}  // namespace
}  // namespace t1000
