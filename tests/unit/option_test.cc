// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/option.h"

#include <gtest/gtest.h>

#include <optional>

#include "fake_tools.h"

namespace t1000 {
namespace {

class FindOptionTest : public testing::Test {
 protected:
  void Find(const std::string& value) {
    FindOptionByValue(tools_.channel, {{{1, 12}}}, value,
                      [this](const OptionByValue& found) {
                        EXPECT_FALSE(found_) << "told twice";
                        found_ = found.node;
                        is_out_of_reach_ = found.is_out_of_reach;
                      });
    tools_.Answer({{"result", {{"objectId", "D"}}}});
    tools_.Answer({{"node", {{"backendNodeId", 1}}}});
  }
  void ExpectReleased() {
    EXPECT_EQ(tools_.Method(), "Runtime.releaseObjectGroup");
  }

  FakeTools tools_;
  std::optional<int32_t> found_;
  bool is_out_of_reach_ = false;
};

TEST_F(FindOptionTest, TellsItsNumber) {
  Find("m");
  tools_.Answer({{"object", {{"objectId", "E"}}}});
  EXPECT_EQ(tools_.Method(), "Runtime.callFunctionOn");
  EXPECT_EQ(tools_.Parameters()["objectId"], "E");
  EXPECT_EQ(tools_.Parameters()["arguments"][0]["value"], "m");
  tools_.Answer({{"result", {{"objectId", "O"}}}});
  EXPECT_EQ(tools_.Method(), "DOM.describeNode");
  EXPECT_EQ(tools_.Parameters()["objectId"], "O");
  EXPECT_FALSE(found_);
  tools_.Answer({{"node", {{"backendNodeId", 34}}}});
  EXPECT_EQ(found_, 34);
  ExpectReleased();
}

TEST_F(FindOptionTest, SaysThatThereIsNone) {
  Find("m");
  tools_.Answer({{"object", {{"objectId", "E"}}}});
  tools_.Answer({{"result", {{"type", "object"}, {"subtype", "null"}}}});
  EXPECT_EQ(found_, 0);
  ExpectReleased();
}

TEST_F(FindOptionTest, GivesUpIfTheListIsGone) {
  Find("m");
  tools_.Refuse();
  EXPECT_EQ(found_, 0);
  EXPECT_FALSE(is_out_of_reach_);
  ExpectReleased();
}

TEST_F(FindOptionTest, SaysThatItDoesNotReachAnotherSite) {
  FindOptionByValue(tools_.channel, {{{1, 7}, {1, 3}}}, "m",
                    [this](const OptionByValue& found) {
                      found_ = found.node;
                      is_out_of_reach_ = found.is_out_of_reach;
                    });
  tools_.Answer({{"result", {{"objectId", "D"}}}});
  tools_.Answer({{"node", {{"backendNodeId", 1}}}});
  tools_.Answer({{"node", {{"frameId", "F"}}}});
  EXPECT_EQ(found_, 0);
  EXPECT_TRUE(is_out_of_reach_);
}

class AskWhetherChosenTest : public testing::Test {
 protected:
  AskWhetherChosenTest() {
    AskWhetherChosen(tools_.channel, {{{1, 12}}},
                     [this](std::optional<bool> is_chosen) {
                       has_told_ = true;
                       is_chosen_ = is_chosen;
                     });
    tools_.Answer({{"result", {{"objectId", "D"}}}});
    tools_.Answer({{"node", {{"backendNodeId", 1}}}});
  }

  FakeTools tools_;
  bool has_told_ = false;
  std::optional<bool> is_chosen_;
};

TEST_F(AskWhetherChosenTest, TellsWhatThePageSays) {
  tools_.Answer({{"object", {{"objectId", "O"}}}});
  EXPECT_EQ(tools_.Parameters()["objectId"], "O");
  tools_.Answer({{"result", {{"value", true}}}});
  EXPECT_EQ(is_chosen_, true);
  EXPECT_EQ(tools_.Method(), "Runtime.releaseObjectGroup");
}

TEST_F(AskWhetherChosenTest, TellsNothingIfItCannotKnow) {
  tools_.Refuse();
  EXPECT_TRUE(has_told_);
  EXPECT_FALSE(is_chosen_);
}

}  // namespace
}  // namespace t1000
