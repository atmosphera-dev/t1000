// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/element.h"

#include <gtest/gtest.h>

#include <optional>
#include <vector>

#include "fake_tools.h"

namespace t1000 {
namespace {

using State = ElementInTools::State;

class FindElementTest : public testing::Test {
 protected:
  void Find(const std::vector<ElementPath::Step>& steps) {
    FindElement(tools_.channel, {steps}, "group",
                [this](const ElementInTools& found) {
                  EXPECT_FALSE(found_) << "told twice";
                  found_ = found;
                });
  }
  void AnswerDocument(int id) {
    EXPECT_EQ(tools_.Parameters()["expression"], "document");
    tools_.Answer({{"result", {{"objectId", "D"}}}});
    EXPECT_EQ(tools_.Method(), "DOM.describeNode");
    EXPECT_EQ(tools_.Parameters()["objectId"], "D");
    tools_.Answer({{"node", {{"backendNodeId", id}}}});
  }

  FakeTools tools_;
  std::optional<ElementInTools> found_;
};

TEST_F(FindElementTest, FindsOneInThePageItself) {
  Find({{1, 12}});
  AnswerDocument(1);
  EXPECT_EQ(tools_.Method(), "DOM.resolveNode");
  EXPECT_EQ(tools_.Parameters()["backendNodeId"], 12);
  EXPECT_FALSE(found_);
  tools_.Answer({{"object", {{"objectId", "E"}}}});
  ASSERT_TRUE(found_);
  EXPECT_EQ(found_->state, State::kFound);
  EXPECT_EQ(found_->object, "E");
}

TEST_F(FindElementTest, GoesThroughTheFrames) {
  Find({{1, 7}, {20, 25}});
  AnswerDocument(1);
  EXPECT_EQ(tools_.Method(), "DOM.describeNode");
  EXPECT_EQ(tools_.Parameters()["backendNodeId"], 7);
  tools_.Answer({{"node", {{"contentDocument", {{"backendNodeId", 20}}}}}});
  EXPECT_EQ(tools_.Method(), "DOM.resolveNode");
  EXPECT_EQ(tools_.Parameters()["backendNodeId"], 25);
  tools_.Answer({{"object", {{"objectId", "E"}}}});
  EXPECT_EQ(found_->state, State::kFound);
}

// The number would mean something else there.
TEST_F(FindElementTest, NeverAsksForWhatIsInAFrameOfAnotherSite) {
  Find({{1, 7}, {1, 3}});
  AnswerDocument(1);
  tools_.Answer({{"node", {{"frameId", "F"}}}});
  EXPECT_EQ(found_->state, State::kOutOfReach);
  EXPECT_TRUE(tools_.IsIdle());
}

TEST_F(FindElementTest, NoticesThatThePageOrAFrameIsAnotherOne) {
  Find({{1, 12}});
  AnswerDocument(2);
  EXPECT_EQ(found_->state, State::kGone);
  found_.reset();
  Find({{1, 7}, {20, 25}});
  AnswerDocument(1);
  tools_.Answer({{"node", {{"contentDocument", {{"backendNodeId", 30}}}}}});
  EXPECT_EQ(found_->state, State::kGone);
  EXPECT_TRUE(tools_.IsIdle());
}

TEST_F(FindElementTest, SaysThatThereIsNone) {
  Find({});
  EXPECT_EQ(found_->state, State::kGone);
  found_.reset();
  Find({{1, 12}});
  AnswerDocument(1);
  tools_.Refuse("No node with given id found");
  EXPECT_EQ(found_->state, State::kGone);
  found_.reset();
  Find({{1, 12}});
  tools_.channel->End();
  tools_.queue->RunDue();
  EXPECT_EQ(found_->state, State::kEnded);
}

}  // namespace
}  // namespace t1000
