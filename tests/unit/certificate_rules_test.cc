// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "certificates/rules.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

#include "certificates/addresses.h"

namespace t1000 {
namespace {

using Refusal = CertificateRefusal;

const std::string kOne(64, '1');
const std::string kTwo(64, '2');

CertificateQuestion Question(const std::string& host,
                             const std::string& address,
                             const std::string& fingerprint = kOne) {
  CertificateQuestion question;
  question.scheme = "https";
  question.host = host;
  question.port = 443;
  question.address = address;
  question.fingerprint = fingerprint;
  question.error = -202;
  question.can_accept = true;
  return question;
}

// The name in the rule that accepts it, or the refusal's number.
std::string Decide(const CertificateQuestion& question,
                   const std::vector<CertificateRule>& rules) {
  const CertificateDecision decision =
      DecideAboutCertificate(question, rules, {});
  return decision.refusal
             ? "refused " + std::to_string(static_cast<int>(*decision.refusal))
             : decision.rule;
}

std::string Refused(Refusal refusal) {
  return "refused " + std::to_string(static_cast<int>(refusal));
}

TEST(CertificateRulesTest, TheDefaultsNeedNameAndAddress) {
  struct Case {
    const char* host;
    const char* address;
    std::string expected;
  };
  const std::string no_rule = Refused(Refusal::kNoRule);
  const std::string elsewhere = Refused(Refusal::kOtherAddress);
  const std::string unknown = Refused(Refusal::kUnknownAddress);
  const Case cases[] = {
      // Development servers on this machine.
      {"localhost", "127.0.0.1", "localhost"},
      {"localhost", "127.9.9.9", "localhost"},
      {"localhost", "::1", "localhost"},
      {"localhost", "::ffff:127.0.0.1", "localhost"},
      {"LocalHost.", "127.0.0.1", "localhost"},
      {"a.b.localhost", "127.0.0.1", "*.localhost"},
      {"shop.test", "::1", "*.test"},
      {"127.0.0.1", "127.0.0.1", "127.0.0.1"},
      {"[::1]", "::1", "[::1]"},
      {"localhost", "192.168.1.5", elsewhere},
      {"shop.test", "10.0.0.1", elsewhere},
      {"shop.test", "93.184.216.34", elsewhere},
      {"127.0.0.2", "127.0.0.2", no_rule},
      {"test", "127.0.0.1", no_rule},
      // *.home in the local network.
      {"nas.home", "10.1.2.3", "*.home"},
      {"nas.home", "172.16.0.1", "*.home"},
      {"nas.home", "172.31.255.255", "*.home"},
      {"nas.home", "192.168.1.5", "*.home"},
      {"nas.home", "169.254.1.1", "*.home"},
      {"nas.home", "fe80::1", "*.home"},
      {"nas.home", "febf::1", "*.home"},
      {"nas.home", "fc00::1", "*.home"},
      {"nas.home", "fd12:3456::1", "*.home"},
      {"nas.home", "::ffff:192.168.1.5", "*.home"},
      {"NAS.Home.", "192.168.1.5", "*.home"},
      {"a.nas.home", "192.168.1.5", "*.home"},
      {"nas.home", "172.15.255.255", elsewhere},
      {"nas.home", "172.32.0.1", elsewhere},
      {"nas.home", "192.169.0.1", elsewhere},
      {"nas.home", "11.0.0.1", elsewhere},
      {"nas.home", "8.8.8.8", elsewhere},
      {"nas.home", "::ffff:8.8.8.8", elsewhere},
      {"nas.home", "fec0::1", elsewhere},
      {"nas.home", "2001:db8::1", elsewhere},
      {"nas.home", "127.0.0.1", elsewhere},
      // Names that only look like it.
      {"home", "192.168.1.5", no_rule},
      {".home", "192.168.1.5", no_rule},
      {"evil-home.com", "192.168.1.5", no_rule},
      {"nas.home.evil.com", "192.168.1.5", no_rule},
      {"evilhome", "192.168.1.5", no_rule},
      // An address alone is never enough.
      {"boa.com", "192.168.1.5", no_rule},
      {"boa.com", "127.0.0.1", no_rule},
      {"192.168.1.5", "192.168.1.5", no_rule},
      // Nobody knows where it is.
      {"localhost", "", unknown},
      {"nas.home", "", unknown},
      {"nas.home", "192.168.1.5 ", unknown},
      {"nas.home", "192.168.1", unknown},
  };
  for (const Case& each : cases) {
    EXPECT_EQ(
        Decide(Question(each.host, each.address), DefaultCertificateRules()),
        each.expected)
        << each.host << " at \"" << each.address << "\"";
  }
}

TEST(CertificateRulesTest, AnyAddressStillHasToBeKnown) {
  const std::vector<CertificateRule> rules = {
      {"shop.example", AddressScope::kAny, ""}};
  for (const char* address : {"8.8.8.8", "192.168.1.5", "::1", "2001:db8::1"}) {
    EXPECT_EQ(Decide(Question("shop.example", address), rules), "shop.example");
  }
  EXPECT_EQ(Decide(Question("shop.example", ""), rules),
            Refused(Refusal::kUnknownAddress));
  EXPECT_EQ(Decide(Question("a.shop.example", "8.8.8.8"), rules),
            Refused(Refusal::kNoRule));
}

TEST(CertificateRulesTest, ARuleWithAFingerprintCountsMoreThanOneWithout) {
  std::vector<CertificateRule> rules = DefaultCertificateRules();
  rules.push_back({"nas.home", AddressScope::kLocalNetwork, kOne});
  EXPECT_EQ(Decide(Question("nas.home", "10.0.0.1", kOne), rules), "nas.home");
  EXPECT_EQ(Decide(Question("nas.home", "10.0.0.1", kTwo), rules),
            Refused(Refusal::kOtherFingerprint));
  EXPECT_EQ(Decide(Question("nas.home", "8.8.8.8", kOne), rules),
            Refused(Refusal::kOtherAddress));
  EXPECT_EQ(Decide(Question("tv.home", "10.0.0.1", kTwo), rules), "*.home");
  rules.push_back({"nas.home", AddressScope::kLocalNetwork, kTwo});
  EXPECT_EQ(Decide(Question("nas.home", "10.0.0.1", kTwo), rules), "nas.home");
}

TEST(CertificateRulesTest, OnlyPeopleGoAgainstARuleThatNamesACertificate) {
  const std::vector<CertificateRule> rules = {
      {"*.home", AddressScope::kLocalNetwork, ""},
      {"nas.home", AddressScope::kLocalNetwork, kOne}};
  const auto only_people = [&](const CertificateQuestion& question,
                               std::vector<CertificateKey> accepted = {}) {
    return DecideAboutCertificate(question, rules, accepted).only_people;
  };
  const CertificateQuestion other = Question("nas.home", "10.0.0.1", kTwo);
  EXPECT_TRUE(only_people(other));
  EXPECT_FALSE(only_people(other, {KeyOf(other)})) << "a person has";
  EXPECT_FALSE(only_people(Question("nas.home", "10.0.0.1", kOne)));
  EXPECT_FALSE(only_people(Question("nas.home", "8.8.8.8", kOne)))
      << "the right one elsewhere";
  EXPECT_FALSE(only_people(Question("tv.home", "8.8.8.8", kTwo)));
  EXPECT_FALSE(only_people(Question("boa.com", "8.8.8.8", kTwo)));
}

TEST(CertificateRulesTest, NobodyAcceptsWhatTheBrowserForbids) {
  CertificateQuestion question = Question("nas.home", "10.0.0.1");
  question.can_accept = false;
  EXPECT_EQ(
      DecideAboutCertificate(question, DefaultCertificateRules(),
                             {{"https", "nas.home", 443, "10.0.0.1", kOne}})
          .refusal,
      Refusal::kNobodyMay);
  EXPECT_EQ(
      Decide(Question("nas.home", "10.0.0.1", ""), DefaultCertificateRules()),
      Refused(Refusal::kNobodyMay));
}

TEST(CertificateRulesTest, ACallCountsForThatSiteCertificateAndAddress) {
  const std::vector<CertificateKey> accepted = {
      {"https", "boa.com", 443, "10.0.0.1", kOne}};
  const auto refusal = [&](const CertificateQuestion& question) {
    return DecideAboutCertificate(question, {}, accepted).refusal;
  };
  EXPECT_EQ(refusal(Question("boa.com", "10.0.0.1")), std::nullopt);
  EXPECT_EQ(refusal(Question("boa.com", "10.0.0.2")), Refusal::kOtherAddress);
  EXPECT_EQ(refusal(Question("boa.com", "10.0.0.1", kTwo)),
            Refusal::kOtherFingerprint);
  EXPECT_EQ(refusal(Question("a.boa.com", "10.0.0.1")), Refusal::kNoRule);
  CertificateQuestion other_port = Question("boa.com", "10.0.0.1");
  other_port.port = 8443;
  EXPECT_EQ(refusal(other_port), Refusal::kNoRule);
  CertificateQuestion other_scheme = Question("boa.com", "10.0.0.1");
  other_scheme.scheme = "wss";
  EXPECT_EQ(refusal(other_scheme), Refusal::kNoRule);
}

TEST(CertificateRulesTest, WarnsOfAPublicNameAtALocalAddress) {
  const auto warns = [](const char* host, const char* address) {
    return IsPublicNameAtLocalAddress(Question(host, address));
  };
  EXPECT_TRUE(warns("boa.com", "192.168.1.5"));
  EXPECT_TRUE(warns("boa.com", "127.0.0.1"));
  EXPECT_TRUE(warns("evil-home.com", "::1"));
  EXPECT_FALSE(warns("boa.com", "8.8.8.8"));
  EXPECT_FALSE(warns("boa.com", ""));
  for (const char* host : {"nas", "nas.home", "nas.local", "nas.home.arpa",
                           "192.168.1.5", "[fd00::1]", "localhost"}) {
    EXPECT_FALSE(warns(host, "192.168.1.5")) << host;
  }
}

TEST(CertificateRulesTest, KnowsTheFormsOfAFingerprint) {
  std::string with_colons = "AB";
  std::string plain = "ab";
  for (int i = 1; i < 32; ++i) {
    with_colons += ":0F";
    plain += "0f";
  }
  EXPECT_EQ(NormalFingerprint(with_colons), plain);
  EXPECT_EQ(NormalFingerprint(plain), plain);
  EXPECT_EQ(NormalFingerprint(plain + "0f"), std::nullopt);
  EXPECT_EQ(NormalFingerprint(std::string(64, 'g')), std::nullopt);
  EXPECT_EQ(NormalFingerprint(""), std::nullopt);
}

TEST(IpAddressTest, TakesOnlyWholeAddresses) {
  EXPECT_EQ(ParseIpAddress("[::1]"), ParseIpAddress("0:0:0:0:0:0:0:1"));
  EXPECT_EQ(ParseIpAddress("::ffff:10.0.0.1"), ParseIpAddress("10.0.0.1"));
  EXPECT_NE(ParseIpAddress("10.0.0.1"), ParseIpAddress("10.0.0.2"));
  for (const std::string& text :
       {std::string("[10.0.0.1]"), std::string("[::1"), std::string("nas.home"),
        std::string("10.0.0.1:443"), std::string("fe80::1%eth0"),
        std::string("10.0.0.1\0", 9), std::string("0x7f.1")}) {
    EXPECT_EQ(ParseIpAddress(text), std::nullopt) << text;
  }
}

}  // namespace
}  // namespace t1000
