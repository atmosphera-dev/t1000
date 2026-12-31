// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/session_agents.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace t1000 {
namespace {

using Changes = std::vector<std::string>;

const Caller kAgent{"claude #1", CallerKind::kAgent};
const Caller kOther{"codex #2", CallerKind::kAgent};
const Caller kPerson{"claude #1", CallerKind::kPerson};

class SessionAgentsTest : public testing::Test {
 protected:
  // What has been told since the last time.
  Changes Told() { return std::exchange(told_, {}); }

  Changes told_;
  SessionAgents agents_{[this](const std::string& session, bool is_left) {
    told_.push_back(session + (is_left ? " left" : " taken"));
  }};
};

TEST_F(SessionAgentsTest, ASessionIsLeftBehindWhenItsAgentIsGone) {
  agents_.Opened(kAgent, "s-1");
  agents_.Opened(kAgent, "s-2");
  agents_.Opened(kOther, "s-3");
  agents_.Used(kAgent, "s-1");
  EXPECT_EQ(Told(), Changes{});
  agents_.Gone(kAgent);
  EXPECT_EQ(Told(), (Changes{"s-1 left", "s-2 left"}));
  agents_.Gone(kAgent);
  EXPECT_EQ(Told(), Changes{}) << "once";
}

TEST_F(SessionAgentsTest, NotIfAnotherAgentHasUsedIt) {
  agents_.Opened(kAgent, "s-1");
  agents_.Used(kOther, "s-1");
  agents_.Gone(kAgent);
  agents_.Gone(kOther);
  EXPECT_EQ(Told(), Changes{});
}

TEST_F(SessionAgentsTest, AnotherAgentTakesItOver) {
  agents_.Opened(kAgent, "s-1");
  agents_.Gone(kAgent);
  Told();
  agents_.Used(kOther, "s-1");
  EXPECT_EQ(Told(), Changes{"s-1 taken"});
}

TEST_F(SessionAgentsTest, AnAgentCanComeBack) {
  agents_.Opened(kAgent, "s-1");
  agents_.Opened(kAgent, "s-2");
  agents_.Gone(kAgent);
  Told();
  agents_.Used(kAgent, "s-1");
  EXPECT_EQ(Told(), (Changes{"s-1 taken", "s-2 taken"}));
}

TEST_F(SessionAgentsTest, AnAgentCanBeGoneBeforeItsSessionIsThere) {
  agents_.Gone(kAgent);
  agents_.Opened(kAgent, "s-1");
  EXPECT_EQ(Told(), Changes{"s-1 left"});
}

TEST_F(SessionAgentsTest, PeopleChangeNothing) {
  agents_.Opened(kPerson, "s-1");
  agents_.Opened(kAgent, "s-2");
  agents_.Used(kPerson, "s-2");
  agents_.Gone(kPerson);
  EXPECT_EQ(Told(), Changes{});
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
  EXPECT_EQ(Told(), Changes{}) << "it has ended";
}

}  // namespace
}  // namespace t1000
