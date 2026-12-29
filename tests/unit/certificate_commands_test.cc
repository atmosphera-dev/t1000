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
  using SessionCommandTest::SessionCommandTest;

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

  static std::string UrlOf(const CertificateQuestion& question) {
    return "https://" + question.host + "/";
  }

  // The view is on its way to |question|'s site. What it answers, and the
  // command's answer after the load has ended as the engine then ends it.
  CallAnswer GoToSite(CertificateQuestion question,
                      const Caller& caller = kAgent) {
    const CallAnswer answer = StartGoingTo(question, caller);
    question.document = document_ + 1;
    answered_ = Engine().OnCertificateQuestion(1, question);
    if (answered_ == CertificateAnswer::kAccept) {
      Arrive(question);
    } else {
      Engine().OnNavigationComplete(1, ++request_, ++document_, question.error);
    }
    Run();
    return answer;
  }
  CallAnswer StartGoingTo(const CertificateQuestion& question,
                          const Caller& caller = kAgent) {
    return CallAs(caller, "tab.goto",
                  {{"tab", tab_}, {"url", UrlOf(question)}});
  }
  // The engine asks only once about what was accepted. So a later load comes
  // without a question.
  void Arrive(const CertificateQuestion& question) {
    Load("Site");
    Engine().OnNavigationState(1, {UrlOf(question), false, false, false});
    Run();
  }
  CallAnswer GoWithoutQuestion(const CertificateQuestion& question,
                               const Caller& caller = kAgent) {
    const CallAnswer answer = StartGoingTo(question, caller);
    Arrive(question);
    return answer;
  }

  // Something of the session's asks, but not the tab's page.
  CertificateAnswer AskElsewhere(CertificateQuestion question) {
    question.document = 999;
    const CertificateAnswer answer =
        Engine().OnCertificateQuestion(other_view_, question);
    Run();
    return answer;
  }
  // A second tab in the same session.
  void OpenOtherTab() {
    const CallAnswer tab = Ask("tab.open", {{"session", session_}});
    other_view_ = engine->sessions[0]->views.back();
    Engine().OnViewReady(other_view_);
    Run();
    other_tab_ = tab.value()["tab"];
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
                    const std::string& address,
                    const std::string& fingerprint = kOne,
                    const Caller& caller = kAgent) {
    return CallAs(caller, "certificate.accept",
                  {{"session", session_},
                   {"host", host},
                   {"port", 443},
                   {"address", address},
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
  EngineViewId other_view_ = 0;
  std::string other_tab_;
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
            Json({{"scheme", "https"},
                  {"host", "boa.com"},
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

  EXPECT_EQ(Accept("BOA.com.", "192.168.1.5").value(),
            Json({{"accepted",
                   {{"scheme", "https"},
                    {"host", "boa.com"},
                    {"port", 443},
                    {"address", "192.168.1.5"},
                    {"fingerprint", kOne}}}}));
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
  const char* const at = "8.8.8.8";
  EXPECT_EQ(Accept("boa.com", at).code(), "unknown-certificate");
  GoToSite(Question("boa.com", at));
  EXPECT_EQ(Accept("boa.com", at, kTwo).code(), "unknown-certificate");
  EXPECT_EQ(Accept("a.boa.com", at).code(), "unknown-certificate");
  EXPECT_EQ(Accept("boa.com", "8.8.4.4").code(), "unknown-certificate");
  EXPECT_EQ(Accept("boa.com", at, "x").code(), "unknown-certificate");
  EXPECT_EQ(Ask("certificate.accept", {{"session", session_},
                                       {"scheme", "wss"},
                                       {"host", "boa.com"},
                                       {"port", 443},
                                       {"address", at},
                                       {"fingerprint", kOne}})
                .code(),
            "unknown-certificate");

  CertificateQuestion forbidden = Question("pinned.com", "8.8.8.8");
  forbidden.can_accept = false;
  const CallAnswer answer = GoToSite(forbidden);
  EXPECT_EQ(answer.error().details["can_accept"], false);
  EXPECT_EQ(answer.error().message.find("certificate.accept"),
            std::string::npos);
  EXPECT_EQ(Accept("pinned.com", at).code(), "cannot-accept");
  GoToSite(Question("behind.proxy", ""));
  EXPECT_EQ(Accept("behind.proxy", "").code(), "cannot-accept");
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

  EXPECT_EQ(Accept("cdn.example.com", "8.8.8.8").code(), "");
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

TEST_F(CertificateCommandsTest, OneCallAcceptsAtOneAddress) {
  GoToSite(Question("boa.com", "10.0.0.1"));
  GoToSite(Question("boa.com", "10.0.0.2"));
  EXPECT_EQ(Accept("boa.com", "10.0.0.1").code(), "");
  EXPECT_EQ(GoToSite(Question("boa.com", "10.0.0.2")).code(),
            "certificate-refused");
  EXPECT_EQ(GoToSite(Question("boa.com", "10.0.0.1")).code(), "");
}

TEST_F(CertificateCommandsTest, ALoadTellsOnlyOfItsOwnRefusal) {
  // Something from the same site was refused for the page, and for another tab.
  OpenOtherTab();
  GoTo("Page");
  AskForResource(Question("boa.com", "10.0.0.1"));
  AskElsewhere(Question("boa.com", "10.0.0.2", kTwo));
  const CallAnswer answer = StartGoingTo(Question("boa.com", "10.0.0.3"));
  Engine().OnNavigationComplete(1, ++request_, ++document_, -202);
  Run();
  EXPECT_EQ(answer.code(), "certificate-refused");
  EXPECT_EQ(answer.error().details, Json({{"status", -202}}));
  EXPECT_EQ(Events("certificate.refused").size(), 1u) << "for the page before";
}

TEST_F(CertificateCommandsTest, AnAnswerHidesOnlyTheEventsOfItsLoad) {
  // The same certificate serves both sites.
  GoTo("Page");
  AskForResource(Question("cdn.boa.com", "8.8.8.8"));
  EXPECT_EQ(EventsWith(GoToSite(Question("boa.com", "8.8.8.8"))),
            std::vector<std::string>{"certificate.refused"});
}

TEST_F(CertificateCommandsTest, NothingElseChangesWhatAPageWasLoadedWith) {
  OpenOtherTab();
  const Json rule = {{"rule", "*.home"}};
  const CertificateQuestion nas = Question("nas.home", "10.0.0.1");
  GoToSite(nas);
  EXPECT_EQ(TabFor(kAgent)["certificate_by"], rule);
  // Another certificate of that site, in another tab and for a resource.
  CertificateQuestion replaced = Question("nas.home", "8.8.8.8", kTwo);
  EXPECT_EQ(AskElsewhere(replaced), CertificateAnswer::kRefuseAll);
  EXPECT_EQ(Accept("nas.home", "8.8.8.8", kTwo).code(), "");
  EXPECT_EQ(TabFor(kAgent)["certificate_by"], rule) << "without a reload";
  EXPECT_EQ(AskElsewhere(replaced), CertificateAnswer::kAccept);
  EXPECT_EQ(AskForResource(replaced), CertificateAnswer::kAccept);
  EXPECT_EQ(TabFor(kAgent)["certificate_by"], rule);
  // A load of its own does. The engine does not ask, so nobody can tell which.
  GoWithoutQuestion(nas);
  EXPECT_EQ(TabFor(kAgent)["certificate"], "accepted");
  EXPECT_FALSE(TabFor(kAgent).contains("certificate_by"));
}

TEST_F(CertificateCommandsTest, ALaterLoadUsesWhatWasAcceptedBefore) {
  const CertificateQuestion nas = Question("nas.home", "10.0.0.1");
  GoToSite(nas);
  Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/"}});
  Load("Elsewhere");
  Engine().OnNavigationState(1, {"http://a/", false, false, false});
  Run();
  EXPECT_FALSE(TabFor(kAgent).contains("certificate"));
  GoWithoutQuestion(nas);
  EXPECT_EQ(TabFor(kAgent)["certificate_by"], Json({{"rule", "*.home"}}));
}

TEST_F(CertificateCommandsTest, ARefusedPageIsNotShownAsAccepted) {
  GoToSite(Question("nas.home", "10.0.0.1"));
  CertificateQuestion revoked = Question("nas.home", "10.0.0.1", kTwo);
  revoked.can_accept = false;
  EXPECT_EQ(GoToSite(revoked).code(), "certificate-refused");
  Engine().OnNavigationState(1, {UrlOf(revoked), false, false, false});
  Run();
  EXPECT_FALSE(TabFor(kPerson).contains("certificate"));
}

TEST_F(CertificateCommandsTest, ABlindfoldHidesWhatWasAskedUnderIt) {
  const CertificateQuestion bank = Question("boa.com", "8.8.8.8");
  const CertificateQuestion other = Question("other.com", "8.8.8.8");
  Blindfold(true, kPerson);
  GoToSite(bank, kPerson);
  EXPECT_TRUE(Events("certificate.refused").empty());
  EXPECT_EQ(Events("certificate.refused", true).size(), 1u);
  EXPECT_EQ(Accept("boa.com", "8.8.8.8", kOne, kPerson).code(), "");
  EXPECT_EQ(GoToSite(bank, kPerson).code(), "");
  GoToSite(other, kPerson);
  GoWithoutQuestion(bank, kPerson);
  EXPECT_FALSE(TabFor(kAgent).contains("certificate"));

  Blindfold(false, kPerson);
  EXPECT_EQ(Accept("other.com", "8.8.8.8").code(), "unknown-certificate");
  EXPECT_EQ(Accept("other.com", "8.8.8.8", kOne, kPerson).code(), "");
  // What was accepted still counts, but who has done it is for people.
  EXPECT_EQ(GoWithoutQuestion(bank).code(), "");
  EXPECT_EQ(TabFor(kAgent)["url"], UrlOf(bank));
  EXPECT_FALSE(TabFor(kAgent).contains("certificate"));
  EXPECT_EQ(TabFor(kPerson)["certificate_by"],
            Json({{"by", "Ann"}, {"by_kind", "person"}}));
  for (const Json& address : Events("tab.address")) {
    EXPECT_FALSE(address.contains("certificate"));
  }
  EXPECT_EQ(Events("tab.address", true).back()["certificate"], "accepted");
  EXPECT_TRUE(Events("certificate.accepted").empty());
}

TEST_F(CertificateCommandsTest, AgentsHearOfARuleOnceTheyMay) {
  const CertificateQuestion nas = Question("nas.home", "10.0.0.1");
  Blindfold(true, kPerson);
  GoToSite(nas, kPerson);
  EXPECT_TRUE(Events("certificate.accepted").empty());
  Blindfold(false, kPerson);
  GoWithoutQuestion(nas);
  EXPECT_EQ(TabFor(kAgent)["certificate_by"], Json({{"rule", "*.home"}}));
}

class PinnedCertificateTest : public CertificateCommandsTest {
 protected:
  PinnedCertificateTest()
      : CertificateCommandsTest({{"nas.home", AddressScope::kAny, kOne}}) {}
};

TEST_F(PinnedCertificateTest, OnlyAPersonAcceptsAnotherOne) {
  const CertificateQuestion other = Question("nas.home", "10.0.0.1", kTwo);
  const CallAnswer refused = GoToSite(other);
  ASSERT_EQ(refused.code(), "certificate-refused");
  const std::string& message = refused.error().message;
  EXPECT_NE(message.find("only a person"), std::string::npos) << message;
  EXPECT_EQ(message.find("certificate.accept"), std::string::npos) << message;
  EXPECT_EQ(refused.error().details["only_people"], true);
  EXPECT_EQ(Events("certificate.refused")[0]["can_accept"], "only-people");

  EXPECT_EQ(Accept("nas.home", "10.0.0.1", kTwo).code(), "only-people");
  EXPECT_EQ(GoToSite(other).code(), "certificate-refused");
  EXPECT_EQ(Accept("nas.home", "10.0.0.1", kTwo, kPerson).code(), "");
  EXPECT_EQ(GoToSite(other).code(), "");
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
