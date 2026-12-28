// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/emulation.h"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <optional>
#include <string>

#include "commands/emulation_json.h"
#include "devtools/network.h"
#include "fake_tools.h"

namespace t1000 {
namespace {

class EmulateTest : public testing::Test {
 protected:
  void Start(const Emulation& wanted) {
    Emulate(tools_.channel, wanted, in_force_,
            [this](EmulationProblem problem) {
              EXPECT_FALSE(problem_) << "told twice";
              problem_ = problem;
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
};

TEST_F(EmulateTest, TellsTheBrowserEverything) {
  Emulation wanted;
  wanted.color_scheme = Emulation::ColorScheme::kDark;
  wanted.reduced_motion = true;
  wanted.touch = true;
  wanted.network = Emulation::Network::kOffline;
  wanted.language = "de-DE";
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
}

// What was there before has to go.
TEST_F(EmulateTest, TakesEverythingBack) {
  Start({});
  auto asked = AnswerAll();
  EXPECT_EQ(asked.size(), 4u);
  EXPECT_EQ(asked["Emulation.setEmulatedMedia"]["features"], Json::array());
  EXPECT_EQ(asked["Emulation.setTouchEmulationEnabled"],
            Json({{"enabled", false}}));
  EXPECT_EQ(asked["Network.emulateNetworkConditions"]["offline"], false);
  EXPECT_EQ(asked["Network.emulateNetworkConditions"]["downloadThroughput"],
            -1);
  EXPECT_EQ(asked["Emulation.setUserAgentOverride"], Json({{"userAgent", ""}}));
}

TEST_F(EmulateTest, KeepsWhatTheBrowserReallyDoes) {
  const Emulation all{Emulation::ColorScheme::kDark, true, true,
                      Emulation::Network::kSlow, "de"};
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
  emulation = {Emulation::ColorScheme::kDark, true, true,
               Emulation::Network::kOffline, "de"};
  EXPECT_EQ(EmulationJson(emulation), Json({{"color_scheme", "dark"},
                                            {"reduced_motion", true},
                                            {"touch", true},
                                            {"network", "offline"},
                                            {"language", "de"}}));
}

}  // namespace
}  // namespace t1000
