// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/emulation.h"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "commands/emulation_json.h"
#include "devtools/network.h"
#include "fake_tools.h"

namespace t1000 {
namespace {

class EmulateTest : public testing::Test {
 protected:
  void Start(const Emulation& wanted) {
    Emulate(tools_.channel, wanted, in_force_, [this](const EmulationEnd& end) {
      EXPECT_FALSE(problem_) << "told twice";
      problem_ = end.problem;
      reason_ = end.reason;
    });
  }
  // Answers everything, and refuses |refused|.
  std::map<std::string, Json> AnswerAll(const std::string& refused = "") {
    std::map<std::string, Json> asked;
    while (!tools_.IsIdle()) {
      EXPECT_FALSE(problem_);
      const std::string method = tools_.Method();
      asked[method] = tools_.Parameters();
      method == refused ? tools_.Refuse() : tools_.Answer(Json::object());
    }
    return asked;
  }

  FakeTools tools_;
  const std::shared_ptr<Emulation> in_force_ = std::make_shared<Emulation>();
  std::optional<EmulationProblem> problem_;
  std::string reason_;
};

TEST_F(EmulateTest, TellsTheBrowserEverything) {
  Emulation wanted;
  wanted.color_scheme = Emulation::ColorScheme::kDark;
  wanted.reduced_motion = true;
  wanted.touch = true;
  wanted.network = Emulation::Network::kOffline;
  wanted.language = "de-DE";
  wanted.locale = "fr-CH";
  wanted.timezone = "Asia/Tokyo";
  Start(wanted);
  auto asked = AnswerAll();
  EXPECT_EQ(problem_, EmulationProblem::kNone);
  EXPECT_EQ(asked["Emulation.setEmulatedMedia"]["features"], Json::parse(R"([
      {"name": "prefers-color-scheme", "value": "dark"},
      {"name": "prefers-reduced-motion", "value": "reduce"}])"));
  EXPECT_EQ(asked["Emulation.setTouchEmulationEnabled"]["enabled"], true);
  EXPECT_EQ(asked["Network.emulateNetworkConditions"]["offline"], true);
  EXPECT_EQ(asked["Network.enable"], NetworkBuffers());
  EXPECT_EQ(asked["Emulation.setUserAgentOverride"]["acceptLanguage"], "de-DE");
  EXPECT_EQ(asked["Emulation.setLocaleOverride"], Json({{"locale", "fr-CH"}}));
  EXPECT_EQ(asked["Emulation.setTimezoneOverride"],
            Json({{"timezoneId", "Asia/Tokyo"}}));
  EXPECT_EQ(*in_force_, wanted);
}

// What was there before has to go.
TEST_F(EmulateTest, TakesEverythingBack) {
  Start({});
  auto asked = AnswerAll();
  EXPECT_EQ(asked.size(), 6u);
  EXPECT_EQ(asked["Emulation.setEmulatedMedia"]["features"], Json::array());
  EXPECT_EQ(asked["Emulation.setTouchEmulationEnabled"],
            Json({{"enabled", false}}));
  EXPECT_EQ(asked["Network.emulateNetworkConditions"]["offline"], false);
  EXPECT_EQ(asked["Network.emulateNetworkConditions"]["downloadThroughput"],
            -1);
  EXPECT_EQ(asked["Emulation.setUserAgentOverride"], Json({{"userAgent", ""}}));
  EXPECT_EQ(asked["Emulation.setLocaleOverride"], Json::object());
  EXPECT_EQ(asked["Emulation.setTimezoneOverride"], Json({{"timezoneId", ""}}));
}

// Chromium looks at the name of a time zone only if there is none in force.
TEST_F(EmulateTest, EndsATimeZoneBeforeTheNextOne) {
  Emulation wanted;
  wanted.timezone = "Asia/Tokyo";
  Start(wanted);
  std::vector<Json> zones;
  while (!tools_.IsIdle()) {
    if (tools_.Method() == "Emulation.setTimezoneOverride") {
      zones.push_back(tools_.Parameters()["timezoneId"]);
    }
    tools_.Answer(Json::object());
  }
  EXPECT_EQ(zones, (std::vector<Json>{"", "Asia/Tokyo"}));
}

// It says so if another tab of the same renderer has one, and this one none.
TEST_F(EmulateTest, HasNoLocaleToEndIfAnotherTabHasOne) {
  Emulation wanted;
  wanted.touch = true;
  Start(wanted);
  AnswerAll("Emulation.setLocaleOverride");
  EXPECT_EQ(problem_, EmulationProblem::kNone);
  EXPECT_EQ(*in_force_, wanted);
  problem_.reset();
  wanted.locale = "de";
  Start(wanted);
  AnswerAll("Emulation.setLocaleOverride");
  EXPECT_EQ(problem_, EmulationProblem::kRefused);
  EXPECT_NE(reason_, "");
  EXPECT_EQ(in_force_->locale, "");
}

TEST_F(EmulateTest, KeepsWhatTheBrowserReallyDoes) {
  Emulation all{Emulation::ColorScheme::kDark, true, true,
                Emulation::Network::kSlow, "de"};
  all.locale = "de-AT";
  all.timezone = "Europe/Vienna";
  Start(all);
  AnswerAll();
  EXPECT_EQ(*in_force_, all);
  problem_.reset();
  Start({});
  AnswerAll("Emulation.setTouchEmulationEnabled");
  Emulation touch;
  touch.touch = true;
  EXPECT_EQ(*in_force_, touch);
}

TEST_F(EmulateTest, SaysWhatWasWrong) {
  const auto problem_with = [this](const std::string& method) {
    problem_.reset();
    Start({});
    AnswerAll(method);
    return problem_;
  };
  EXPECT_EQ(problem_with("Emulation.setEmulatedMedia"),
            EmulationProblem::kRefused);
  problem_.reset();
  Start({});
  tools_.channel->End();
  tools_.queue->RunDue();
  EXPECT_EQ(problem_, EmulationProblem::kEnded);
}

TEST(IsLanguageTest, KnowsTheForm) {
  for (const char* language :
       {"de", "de-DE", "zh-Hant-TW", "fil", "EN-us", "en-x-test",
        "en-US-u-ca-gregory", "sl-rozaj-biske-1994"}) {
    EXPECT_TRUE(IsLanguage(language)) << language;
  }
  for (const char* other :
       {"", "d", "german", "de_DE", "de-", "-de", "d1", "de--DE", "de, en",
        "de-D", "de-123456789", "en-x", "de\r\nX: 1"}) {
    EXPECT_FALSE(IsLanguage(other)) << other;
  }
}

TEST(EmulationJsonTest, TellsOnlyWhatIsPretended) {
  EXPECT_EQ(EmulationJson({}), Json::object());
  Emulation emulation;
  emulation.color_scheme = Emulation::ColorScheme::kLight;
  emulation.network = Emulation::Network::kSlow;
  EXPECT_EQ(EmulationJson(emulation),
            Json({{"color_scheme", "light"}, {"network", "slow"}}));
  emulation = {Emulation::ColorScheme::kDark,
               true,
               true,
               Emulation::Network::kOffline,
               "de",
               "de-AT",
               "Europe/Vienna"};
  EXPECT_EQ(EmulationJson(emulation), Json({{"color_scheme", "dark"},
                                            {"reduced_motion", true},
                                            {"touch", true},
                                            {"network", "offline"},
                                            {"language", "de"},
                                            {"locale", "de-AT"},
                                            {"timezone", "Europe/Vienna"}}));
}

}  // namespace
}  // namespace t1000
