// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/certificate_commands.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "session_command_test.h"

namespace t1000 {
namespace {

const std::string kOne(64, '1');
const std::string kTwo(64, '2');

class CertificateCommandsTest : public SessionCommandTest {
 protected:
  void SetUp() override { OpenTab(); }

  static CertificateQuestion Question(const std::string& host,
                                      const std::string& address,
                                      const std::string& fingerprint = kOne) {
    CertificateQuestion question;
    question.scheme = "https";
    question.host = host;
    question.port = 443;
    question.address = address;
    question.fingerprint = fingerprint;
    question.error = -202;
    question.problems = {CertificateProblem::kUnknownIssuer,
                         CertificateProblem::kOutOfDate};
    question.can_accept = true;
    question.is_page = true;
    return question;
  }

  // The view is on its way to |question|'s site. What it answers, and the
  // command's answer after the load has ended as the engine then ends it.
  CallAnswer GoToSite(CertificateQuestion question,
                      const Caller& caller = kAgent) {
    const std::string url = "https://" + question.host + "/";
    const CallAnswer answer =
        CallAs(caller, "tab.goto", {{"tab", tab_}, {"url", url}});
    question.document = document_ + 1;
    answered_ = Engine().OnCertificateQuestion(1, question);
    if (answered_ == CertificateAnswer::kAccept) {
      Load("Site");
      Engine().OnNavigationState(1, {url, false, false, false});
    } else {
      Engine().OnNavigationComplete(1, ++request_, ++document_, question.error);
    }
    Run();
    return answer;
  }

  CertificateAnswer AskForResource(CertificateQuestion question) {
    question.document = document_;
    question.is_page = false;
    const CertificateAnswer answer =
        Engine().OnCertificateQuestion(1, question);
    Run();
    return answer;
  }

  CallAnswer Accept(const std::string& host,
                    const std::string& fingerprint = kOne,
                    const Caller& caller = kAgent) {
    return CallAs(caller, "certificate.accept",
                  {{"session", session_},
                   {"host", host},
                   {"port", 443},
                   {"fingerprint", fingerprint}});
  }

  Json TabFor(const Caller& caller) {
    return CallAs(caller, "session.list").value()["sessions"][0]["tabs"][0];
  }

  // The data of all events with this name, for agents or for people.
  std::vector<Json> Events(const std::string& name, bool for_people = false) {
    std::vector<Json> found;
    for (const Event& event : for_people ? people_heard_ : emitted_) {
      if (event.name == name) {
        found.push_back(event.data);
      }
    }
    return found;
  }

  CertificateAnswer answered_ = CertificateAnswer::kRefuse;
};

TEST_F(CertificateCommandsTest, ARuleOpensASiteAndTellsOnce) {
  const CallAnswer answer = GoToSite(Question("nas.home", "192.168.1.5"));
  EXPECT_EQ(answered_, CertificateAnswer::kAccept);
  EXPECT_EQ(answer.code(), "");
  EXPECT_EQ(EventsWith(answer),
            std::vector<std::string>{"certificate.accepted"});
  EXPECT_EQ(EventsWith(GoToSite(Question("nas.home", "192.168.1.5"))),
            std::vector<std::string>());
  const std::vector<Json> events = Events("certificate.accepted");
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0]["host"], "nas.home");
  EXPECT_EQ(events[0]["port"], 443);
  EXPECT_EQ(events[0]["address"], "192.168.1.5");
  EXPECT_EQ(events[0]["rule"], "*.home");
  EXPECT_EQ(events[0]["tab"], tab_);

  const Json tab = TabFor(kAgent);
  EXPECT_EQ(tab["certificate"], "accepted");
  EXPECT_EQ(tab["certificate_by"], Json({{"rule", "*.home"}}));
  const std::vector<Json> addresses = Events("tab.address", true);
  ASSERT_FALSE(addresses.empty());
  EXPECT_EQ(addresses.back()["certificate_by"], Json({{"rule", "*.home"}}));

  Ask("tab.goto", {{"tab", tab_}, {"url", "https://trusted.example/"}});
  Load("Trusted");
  Engine().OnNavigationState(1,
                             {"https://trusted.example/", false, false, false});
  Run();
  EXPECT_FALSE(TabFor(kAgent).contains("certificate"));
}

TEST_F(CertificateCommandsTest, SaysWhyASiteStaysClosedAndOpensItOnACall) {
  const CertificateQuestion bank = Question("boa.com", "192.168.1.5");
  const CallAnswer refused = GoToSite(bank);
  EXPECT_EQ(answered_, CertificateAnswer::kRefuseAll);
  ASSERT_EQ(refused.code(), "certificate-refused");
  EXPECT_EQ(refused.error().details,
            Json({{"host", "boa.com"},
                  {"port", 443},
                  {"address", "192.168.1.5"},
                  {"fingerprint", kOne},
                  {"problems", {"unknown-issuer", "out-of-date"}},
                  {"can_accept", true},
                  {"public_name_at_local_address", true},
                  {"status", -202}}));
  const std::string& message = refused.error().message;
  EXPECT_NE(message.find("192.168.1.5"), std::string::npos) << message;
  EXPECT_NE(message.find("Take care"), std::string::npos) << message;
  EXPECT_NE(message.find("certificate.accept"), std::string::npos) << message;
  // The answer has told it already.
  EXPECT_EQ(EventsWith(refused), std::vector<std::string>());
  ASSERT_EQ(Events("certificate.refused").size(), 1u);
  EXPECT_EQ(Events("certificate.refused")[0]["for"], "page");

  EXPECT_EQ(Accept("BOA.com.").value(), Json({{"accepted", true}}));
  EXPECT_EQ(GoToSite(bank).code(), "");
  EXPECT_EQ(answered_, CertificateAnswer::kAccept);
  EXPECT_EQ(TabFor(kAgent)["certificate_by"],
            Json({{"by", "claude"}, {"by_kind", "agent"}}));
  EXPECT_EQ(Events("certificate.accepted").size(), 1u);

  // Neither another certificate nor another address.
  const CallAnswer other = GoToSite(Question("boa.com", "192.168.1.5", kTwo));
  EXPECT_EQ(other.code(), "certificate-refused");
  EXPECT_NE(other.error().message.find("listening in"), std::string::npos);
  EXPECT_EQ(GoToSite(Question("boa.com", "192.168.1.6")).code(),
            "certificate-refused");
}

TEST_F(CertificateCommandsTest, AcceptsOnlyWhatWasRefusedInThisSession) {
  EXPECT_EQ(Accept("boa.com").code(), "unknown-certificate");
  GoToSite(Question("boa.com", "8.8.8.8"));
  EXPECT_EQ(Accept("boa.com", kTwo).code(), "unknown-certificate");
  EXPECT_EQ(Accept("a.boa.com").code(), "unknown-certificate");
  EXPECT_EQ(Accept("boa.com", "x").code(), "unknown-certificate");

  CertificateQuestion forbidden = Question("pinned.com", "8.8.8.8");
  forbidden.can_accept = false;
  const CallAnswer answer = GoToSite(forbidden);
  EXPECT_EQ(answer.error().details["can_accept"], false);
  EXPECT_EQ(answer.error().message.find("certificate.accept"),
            std::string::npos);
  EXPECT_EQ(Accept("pinned.com").code(), "cannot-accept");
  GoToSite(Question("behind.proxy", ""));
  EXPECT_EQ(Accept("behind.proxy").code(), "cannot-accept");
}

TEST_F(CertificateCommandsTest, ListsWhatAPageDidNotGet) {
  GoTo("Page");
  EXPECT_EQ(AskForResource(Question("cdn.example.com", "8.8.8.8")),
            CertificateAnswer::kRefuse);
  // It does not keep the page from what a rule accepts.
  EXPECT_EQ(AskForResource(Question("nas.home", "10.0.0.1")),
            CertificateAnswer::kAccept);
  const Json refused = TabFor(kAgent)["refused_certificates"];
  ASSERT_EQ(refused.size(), 1u);
  EXPECT_EQ(refused[0]["host"], "cdn.example.com");
  ASSERT_EQ(Events("certificate.refused").size(), 1u);
  EXPECT_EQ(Events("certificate.refused")[0]["for"], "resource");

  EXPECT_EQ(Accept("cdn.example.com").code(), "");
  EXPECT_EQ(AskForResource(Question("cdn.example.com", "8.8.8.8")),
            CertificateAnswer::kAccept);
  GoTo("Next");
  EXPECT_FALSE(TabFor(kAgent).contains("refused_certificates"));
}

TEST_F(CertificateCommandsTest, APageCannotGoOnAskingForEver) {
  GoTo("Page");
  size_t asked = 0;
  CertificateAnswer answer = CertificateAnswer::kRefuse;
  while (answer == CertificateAnswer::kRefuse) {
    ASSERT_LT(asked, 1000u);
    answer = AskForResource(
        Question("h" + std::to_string(++asked) + ".com", "8.8.8.8"));
  }
  EXPECT_EQ(answer, CertificateAnswer::kRefuseAll);
  EXPECT_EQ(asked, SessionCertificates::kMostForDocument);
}

TEST_F(CertificateCommandsTest, ABlindfoldHidesWhatWasAskedUnderIt) {
  Blindfold(true, kPerson);
  GoToSite(Question("boa.com", "8.8.8.8"), kPerson);
  EXPECT_TRUE(Events("certificate.refused").empty());
  EXPECT_EQ(Events("certificate.refused", true).size(), 1u);
  EXPECT_EQ(Accept("boa.com", kOne, kPerson).code(), "");
  EXPECT_EQ(GoToSite(Question("boa.com", "8.8.8.8"), kPerson).code(), "");
  GoToSite(Question("other.com", "8.8.8.8"), kPerson);
  GoToSite(Question("boa.com", "8.8.8.8"), kPerson);
  EXPECT_TRUE(Events("certificate.accepted").empty());
  EXPECT_FALSE(TabFor(kAgent).contains("certificate"));

  Blindfold(false, kPerson);
  EXPECT_EQ(Accept("other.com").code(), "unknown-certificate");
  EXPECT_EQ(Accept("other.com", kOne, kPerson).code(), "");
  EXPECT_TRUE(Events("certificate.accepted").empty());
  // What was accepted still counts, and now agents hear of it.
  EXPECT_EQ(GoToSite(Question("boa.com", "8.8.8.8")).code(), "");
  EXPECT_EQ(Events("certificate.accepted").size(), 1u);
}

TEST(SiteWithCertificateTest, ReadsTheAddressesOfTheBrowser) {
  using Site = std::pair<std::string, int>;
  EXPECT_EQ(SiteWithCertificate("https://nas.home/a:1/b?c@d"),
            Site("nas.home", 443));
  EXPECT_EQ(SiteWithCertificate("https://nas.home:8443"),
            Site("nas.home", 8443));
  EXPECT_EQ(SiteWithCertificate("https://boa.com@nas.home/"),
            Site("nas.home", 443));
  EXPECT_EQ(SiteWithCertificate("https://[::1]/"), Site("[::1]", 443));
  EXPECT_EQ(SiteWithCertificate("https://[::1]:1/"), Site("[::1]", 1));
  EXPECT_EQ(SiteWithCertificate("http://nas.home/"), std::nullopt);
  EXPECT_EQ(SiteWithCertificate("about:blank"), std::nullopt);
}

}  // namespace
}  // namespace t1000
