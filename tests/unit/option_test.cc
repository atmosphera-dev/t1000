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
    FindOptionByValue(tools_.channel, {{{1, 12}}}, value, [this](int32_t node) {
      EXPECT_FALSE(found_) << "told twice";
      found_ = node;
    });
    tools_.Answer({{"result", {{"objectId", "D"}}}});
    tools_.Answer({{"node", {{"backendNodeId", 1}}}});
  }
  void ExpectReleased() {
    EXPECT_EQ(tools_.Method(), "Runtime.releaseObjectGroup");
  }

  FakeTools tools_;
  std::optional<int32_t> found_;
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
  ExpectReleased();
}

}  // namespace
}  // namespace t1000
