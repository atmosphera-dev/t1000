// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What real pages find when their tab pretends something.
#include <gtest/gtest.h>

#include <string>

#include "session_fixture.h"

namespace t1000 {
namespace {

const std::string kAgent = InputCaller({"one", CallerKind::kAgent});

class EmulationTest : public SessionTest {
 protected:
  void SetUp() override {
    SessionTest::SetUp();
    session_ = OpenSession();
    ASSERT_NE(session_, "");
    tab_ = OpenTab(session_);
    ExpectLoads(tab_, "/page/shop", "shop");
  }

  EmulationProblem Pretend(const Emulation& wanted) {
    Pending<EmulateResult> result;
    manager_->Do([&, done = result.Function()](SessionActions& actions) {
      actions.Emulate(tab_, kAgent, wanted, done);
    });
    return result.Get().problem;
  }
  // As JSON, or what went wrong.
  std::string Value(const std::string& script) {
    Pending<RunScriptResult> result;
    manager_->Do([&, done = result.Function()](SessionActions& actions) {
      RunScriptOptions options;
      options.script = script;
      actions.RunScript(tab_, kAgent, options, nullptr, done);
    });
    const ScriptResult ran = result.Get().script;
    return ran.value ? ran.value->dump() : "none: " + ran.error;
  }
  std::string Look() {
    return Value(
        "[matchMedia('(prefers-color-scheme: dark)').matches,"
        "matchMedia('(prefers-reduced-motion: reduce)').matches,"
        "navigator.maxTouchPoints, navigator.language, navigator.onLine]");
  }

  std::string session_;
  std::string tab_;
};

TEST_F(EmulationTest, APageFindsWhatItsTabPretends) {
  const std::string before = Look();
  const std::string agent = Value("navigator.userAgent");
  Emulation wanted;
  wanted.color_scheme = Emulation::ColorScheme::kDark;
  wanted.reduced_motion = true;
  wanted.touch = true;
  wanted.language = "de-DE";
  ASSERT_EQ(Pretend(wanted), EmulationProblem::kNone);
  ExpectLoads(tab_, "/page/next", "next");
  EXPECT_EQ(Look(), "[true,true,5,\"de-DE\",true]");
  EXPECT_EQ(Value("navigator.userAgent"), agent);
  // The server hears of the language, too.
  server_.SetPage("/plain", "<title>plain</title>");
  Pending<ListRequestsResult> listening;
  manager_->ListRequests(tab_, {}, listening.Function());
  listening.Get();
  ExpectLoads(tab_, "/plain", "plain");
  Pending<ListRequestsResult> list;
  manager_->ListRequests(tab_, {}, list.Function());
  const auto requests = list.Get().network.requests;
  ASSERT_FALSE(requests.empty());
  EXPECT_NE(requests[0].sent.at("accept-language").find("de-DE"),
            std::string::npos);

  const auto tab = List().at(0).tabs.at(0);
  ASSERT_TRUE(tab.emulation);
  EXPECT_EQ(tab.emulation->what, wanted);
  EXPECT_EQ(tab.emulation->by, kAgent);
  ASSERT_EQ(Pretend({}), EmulationProblem::kNone);
  ExpectLoads(tab_, "/page/last", "last");
  EXPECT_EQ(Look(), before);
  EXPECT_FALSE(List().at(0).tabs.at(0).emulation);
}

TEST_F(EmulationTest, HasNoNetworkOrASlowOne) {
  const std::string ask =
      "await fetch('/page/a').then(answer => answer.text())"
      ".then(() => 'there', () => 'failed')";
  EXPECT_EQ(Value(ask), "\"there\"");
  Emulation wanted;
  wanted.network = Emulation::Network::kOffline;
  ASSERT_EQ(Pretend(wanted), EmulationProblem::kNone);
  EXPECT_EQ(Value(ask), "\"failed\"");
  EXPECT_EQ(Value("navigator.onLine"), "false");
  EXPECT_EQ(GoTo(tab_, "/page/b").outcome, NavigationOutcome::kNetworkError);
  wanted.network = Emulation::Network::kSlow;
  ASSERT_EQ(Pretend(wanted), EmulationProblem::kNone);
  ExpectLoads(tab_, "/page/c", "c");
  // It cannot be faster than this.
  EXPECT_EQ(Value("const start = performance.now(); " + std::string("await ") +
                  "fetch('/page/a'); return performance.now() - start > 500"),
            "true");
}

TEST_F(EmulationTest, ChangesNothingIfAWordIsWrong) {
  Emulation wanted;
  wanted.language = "de-DE";
  ASSERT_EQ(Pretend(wanted), EmulationProblem::kNone);
  Emulation wrong;
  wrong.color_scheme = Emulation::ColorScheme::kDark;
  wrong.language = "no such language";
  EXPECT_EQ(Pretend(wrong), EmulationProblem::kBadLanguage);
  EXPECT_EQ(Value("[navigator.language,"
                  "matchMedia('(prefers-color-scheme: dark)').matches]"),
            "[\"de-DE\",false]");
  EXPECT_EQ(List().at(0).tabs.at(0).emulation->what, wanted);
}

TEST_F(EmulationTest, EndsWithWhoeverWantedIt) {
  Emulation wanted;
  wanted.color_scheme = Emulation::ColorScheme::kDark;
  ASSERT_EQ(Pretend(wanted), EmulationProblem::kNone);
  const std::string look = "matchMedia('(prefers-color-scheme: dark)').matches";
  const auto gone = [this](const std::string& caller) {
    core_->queue()->Post([this, caller] { manager_->EndEmulations(caller); });
  };
  gone(InputCaller({"two", CallerKind::kAgent}));
  EXPECT_EQ(Value(look), "true");
  gone(kAgent);
  EXPECT_EQ(Value(look), "false");
  EXPECT_FALSE(List().at(0).tabs.at(0).emulation);
}

}  // namespace
}  // namespace t1000
