// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/session_agents.h"

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "fake_clock.h"

namespace t1000 {
namespace {

using Sessions = std::vector<std::string>;

const Caller kAgent{"claude #1", CallerKind::kAgent};
const Caller kOther{"codex #2", CallerKind::kAgent};
const Caller kPerson{"claude #1", CallerKind::kPerson};

class SessionAgentsTest : public testing::Test {
 protected:
  // Those that were left behind since the last time.
  Sessions Told() { return std::exchange(told_, {}); }
  bool IsLeft(const std::string& session) const {
    return agents_.UseOf(session).is_left_behind;
  }

  FakeClock clock_;
  Sessions told_;
  SessionAgents agents_{
      std::make_shared<TaskQueue>(clock_.AsClock()),
      [this](const std::string& session) { told_.push_back(session); }};
};

TEST_F(SessionAgentsTest, ASessionIsLeftBehindWhenItsAgentIsGone) {
  agents_.Opened(kAgent, "s-1");
  agents_.Opened(kAgent, "s-2");
  agents_.Opened(kOther, "s-3");
  agents_.Called(kAgent, "s-1");
  EXPECT_FALSE(IsLeft("s-1"));
  agents_.Gone(kAgent);
  EXPECT_EQ(Told(), (Sessions{"s-1", "s-2"}));
  EXPECT_TRUE(IsLeft("s-1"));
  EXPECT_FALSE(IsLeft("s-3"));
  agents_.Gone(kAgent);
  EXPECT_EQ(Told(), Sessions{}) << "once";
}

TEST_F(SessionAgentsTest, NotIfAnotherAgentHasUsedIt) {
  agents_.Opened(kAgent, "s-1");
  agents_.Called(kOther, "s-1");
  agents_.Gone(kAgent);
  agents_.Gone(kOther);
  EXPECT_EQ(Told(), Sessions{});
  EXPECT_FALSE(IsLeft("s-1"));
}

TEST_F(SessionAgentsTest, NorIfThatWasBeforeItWasOpen) {
  agents_.Called(kOther, "s-1");
  agents_.Opened(kAgent, "s-1");
  agents_.Gone(kAgent);
  EXPECT_FALSE(IsLeft("s-1"));
}

TEST_F(SessionAgentsTest, AnotherAgentTakesItOver) {
  agents_.Opened(kAgent, "s-1");
  agents_.Gone(kAgent);
  agents_.Called(kOther, "s-1");
  EXPECT_FALSE(IsLeft("s-1"));
}

TEST_F(SessionAgentsTest, AnAgentIsBackWithItsFirstCall) {
  agents_.Opened(kAgent, "s-1");
  agents_.Gone(kAgent);
  agents_.Called(kAgent, "");
  EXPECT_FALSE(IsLeft("s-1"));
  Told();
  agents_.Opened(kAgent, "s-2");
  EXPECT_EQ(Told(), Sessions{});
  agents_.Gone(kAgent);
  EXPECT_EQ(Told(), (Sessions{"s-1", "s-2"}));
}

TEST_F(SessionAgentsTest, AnAgentCanBeGoneBeforeItsSessionIsThere) {
  agents_.Called(kAgent, "");
  agents_.Gone(kAgent);
  agents_.Opened(kAgent, "s-1");
  EXPECT_EQ(Told(), Sessions{"s-1"});
}

TEST_F(SessionAgentsTest, KnowsTheLastUseOfAnybody) {
  EXPECT_FALSE(agents_.UseOf("s-1").last);
  agents_.Called(kAgent, "s-1");
  const auto first = agents_.UseOf("s-1").last;
  clock_.Advance(std::chrono::minutes(5));
  agents_.Called(kPerson, "s-1");
  EXPECT_EQ(*agents_.UseOf("s-1").last - *first, std::chrono::minutes(5));
  agents_.Ended("s-1");
  EXPECT_FALSE(agents_.UseOf("s-1").last);
}

TEST_F(SessionAgentsTest, PeopleTakeNothingOver) {
  agents_.Opened(kPerson, "s-1");
  agents_.Opened(kAgent, "s-2");
  agents_.Called(kPerson, "s-2");
  agents_.Gone(kPerson);
  EXPECT_EQ(Told(), Sessions{});
  agents_.Gone(kAgent);
  EXPECT_TRUE(IsLeft("s-2"));
  EXPECT_FALSE(agents_.HasOpened(kPerson, "s-1"));
  EXPECT_FALSE(agents_.HasOpened(kPerson, "s-2"));
}

TEST_F(SessionAgentsTest, KnowsWhoHasOpenedWhat) {
  agents_.Opened(kAgent, "s-1");
  EXPECT_TRUE(agents_.HasOpened(kAgent, "s-1"));
  EXPECT_FALSE(agents_.HasOpened(kOther, "s-1"));
  EXPECT_FALSE(agents_.HasOpened(kAgent, "s-2"));
  agents_.Ended("s-1");
  EXPECT_FALSE(agents_.HasOpened(kAgent, "s-1"));
  agents_.Gone(kAgent);
  EXPECT_EQ(Told(), Sessions{}) << "it has ended";
}

}  // namespace
}  // namespace t1000
