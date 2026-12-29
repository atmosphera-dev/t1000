// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/element_reader.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "fake_tools.h"

namespace t1000 {
namespace {

using State = ElementInTools::State;

class ElementReaderTest : public testing::Test {
 protected:
  ElementReader::JobId Read(int node = 12) {
    DetailsQuery query;
    query.path = {{{1, node}}};
    query.most_characters = 10;
    return reader_->Read(query, [this](const ElementDetails& details) {
      done_.push_back(details);
    });
  }
  void Expect(const std::string& method, const Json& result) {
    ASSERT_EQ(tools_.Method(), method);
    tools_.Answer(result);
  }
  // Up to the object of the element.
  void Find() {
    Expect("Runtime.evaluate", {{"result", {{"objectId", "D"}}}});
    Expect("DOM.describeNode", {{"node", {{"backendNodeId", 1}}}});
    Expect("DOM.resolveNode", {{"object", {{"objectId", "E"}}}});
  }
  void ReadAll(const std::string& html) {
    Find();
    ReadFound(html);
  }
  void ReadFound(const std::string& html) {
    Expect("Runtime.callFunctionOn",
           {{"result", {{"value", {{"html", html}, {"length", 50}}}}}});
    Expect("DOM.getBoxModel", Json::object());
    Expect("DOM.enable", Json::object());
    Expect("DOM.getDocument", Json::object());
    Expect("CSS.enable", Json::object());
    Expect("DOM.requestNode", {{"nodeId", 3}});
    EXPECT_EQ(tools_.Parameters()["nodeId"], 3);
    Expect("CSS.getMatchedStylesForNode",
           Json::parse(R"js({"matchedCSSRules":[{"rule":{"origin":"regular",
             "styleSheetId":"S","selectorList":{"text":"p"},"style":{
             "cssProperties":[{"name":"color","value":"red","text":"x",
             "range":{"startLine":1}}]}}}]})js"));
    Expect("CSS.getComputedStyleForNode",
           {{"computedStyle", {{{"name", "color"}, {"value", "red!"}}}}});
  }
  void CleanUp() {
    Expect("CSS.disable", Json::object());
    Expect("DOM.disable", Json::object());
    Expect("Runtime.releaseObjectGroup", Json::object());
  }

  FakeTools tools_;
  std::vector<ElementDetails> done_;
  const std::shared_ptr<ElementReader> reader_ =
      std::make_shared<ElementReader>(tools_.channel);
};

TEST_F(ElementReaderTest, ReadsAnElementAndTurnsEverythingOff) {
  Read();
  reader_->OnEvent("CSS.styleSheetAdded", {{"header",
                                            {{"styleSheetId", "S"},
                                             {"sourceURL", "http://a/"},
                                             {"startLine", 4}}}});
  ReadAll("<p>");
  ASSERT_EQ(done_.size(), 1u);
  EXPECT_EQ(done_[0].state, State::kFound);
  EXPECT_EQ(done_[0].html, "<p>");
  EXPECT_EQ(done_[0].characters, 50u);
  EXPECT_FALSE(done_[0].box);
  ASSERT_EQ(done_[0].styles.size(), 1u);
  EXPECT_EQ(done_[0].styles[0].value, "red!");
  EXPECT_EQ(done_[0].styles[0].at, "http://a/:6");
  CleanUp();
  EXPECT_TRUE(tools_.IsIdle());
}

// The first one would turn off what the second one needs.
TEST_F(ElementReaderTest, ReadsOneAfterTheOther) {
  Read();
  Read();
  ReadAll("<p>");
  EXPECT_EQ(done_.size(), 1u);
  CleanUp();
  ReadAll("<b>");
  ASSERT_EQ(done_.size(), 2u);
  EXPECT_EQ(done_[1].html, "<b>");
  tools_.channel->End();
  tools_.queue->RunDue();
}

TEST_F(ElementReaderTest, WhoeverHearsOfOneMayOrderTheNext) {
  int told = 0;
  DetailsQuery query;
  query.path = {{{1, 12}}};
  reader_->Read(query, [&](const ElementDetails&) {
    ++told;
    Read(13);
  });
  Expect("Runtime.evaluate", {{"result", {{"objectId", "D"}}}});
  Expect("DOM.describeNode", {{"node", {{"backendNodeId", 5}}}});  // Gone.
  EXPECT_EQ(told, 1);
  Expect("Runtime.releaseObjectGroup", Json::object());
  Find();
  EXPECT_EQ(tools_.Method(), "Runtime.callFunctionOn");
  tools_.Skip();
  EXPECT_EQ(tools_.Method(), "DOM.getBoxModel") << "it was started only once";
  tools_.Skip();
  EXPECT_TRUE(tools_.IsIdle());
  tools_.channel->End();
  tools_.queue->RunDue();
  EXPECT_EQ(told, 1);
  EXPECT_EQ(done_.size(), 1u);
}

TEST_F(ElementReaderTest, SaysThatThereIsNone) {
  Read();
  Read();
  Expect("Runtime.evaluate", {{"result", {{"objectId", "D"}}}});
  Expect("DOM.describeNode", {{"node", {{"backendNodeId", 2}}}});
  ASSERT_EQ(done_.size(), 1u);
  EXPECT_EQ(done_[0].state, State::kGone);
  Expect("Runtime.releaseObjectGroup", Json::object());
  EXPECT_EQ(tools_.Method(), "Runtime.evaluate") << "the next one";
  tools_.channel->End();
  tools_.queue->RunDue();
  ASSERT_EQ(done_.size(), 2u);
  EXPECT_EQ(done_[1].state, State::kEnded);
}

// The page may never answer.
TEST_F(ElementReaderTest, GoesOnAfterOneThatNobodyWaitsForAnyMore) {
  const auto first = Read(1);
  const auto second = Read(2);
  Read(3);
  reader_->Forget(second);
  reader_->Forget(first);
  // Too late.
  Expect("Runtime.evaluate", {{"result", {{"objectId", "OLD"}}}});
  Expect("CSS.disable", Json::object());
  Expect("DOM.disable", Json::object());
  Expect("Runtime.releaseObjectGroup", Json::object());
  Expect("Runtime.evaluate", {{"result", {{"objectId", "D"}}}});
  EXPECT_EQ(tools_.Method(), "DOM.describeNode");
  EXPECT_EQ(tools_.Parameters()["objectId"], "OLD");
  tools_.Refuse();  // So that one finds nothing, which is of no interest.
  EXPECT_TRUE(done_.empty());
  Expect("DOM.describeNode", {{"node", {{"backendNodeId", 1}}}});
  Expect("DOM.resolveNode", {{"object", {{"objectId", "E"}}}});
  ReadFound("<p>");
  CleanUp();
  ASSERT_EQ(done_.size(), 1u);
  EXPECT_EQ(done_[0].html, "<p>");
  EXPECT_TRUE(tools_.IsIdle());
}

// Or else the browser would keep the element for good.
TEST_F(ElementReaderTest, LetsGoOfAnElementThatIsFoundTooLate) {
  const auto job = Read(1);
  Expect("Runtime.evaluate", {{"result", {{"objectId", "D"}}}});
  Expect("DOM.describeNode", {{"node", {{"backendNodeId", 1}}}});
  reader_->Forget(job);
  Expect("DOM.resolveNode", {{"object", {{"objectId", "E"}}}});
  Expect("CSS.disable", Json::object());
  Expect("DOM.disable", Json::object());
  Expect("Runtime.releaseObjectGroup", Json::object());
  EXPECT_EQ(tools_.Method(), "Runtime.releaseObjectGroup") << "once more";
  EXPECT_TRUE(done_.empty());
}

TEST_F(ElementReaderTest, EndsInTheMiddle) {
  Read();
  Find();
  tools_.channel->End();
  tools_.queue->RunDue();
  ASSERT_EQ(done_.size(), 1u);
  EXPECT_EQ(done_[0].state, State::kEnded);
}

TEST(ReadBoxTest, ReadsTheFourBoxes) {
  const auto quad = [](double left, double top, double right, double bottom) {
    return Json({left, top, right, top, right, bottom, left, bottom});
  };
  const auto box = ReadBox({{"model",
                             {{"margin", quad(0, 0, 100, 100)},
                              {"border", quad(10, 5, 90, 95)},
                              {"padding", quad(11, 6, 89, 94)},
                              {"content", quad(11, 6, 80, 90)}}}});
  ASSERT_TRUE(box);
  EXPECT_EQ(box->x, 10);
  EXPECT_EQ(box->y, 5);
  EXPECT_EQ(box->width, 80);
  EXPECT_EQ(box->height, 90);
  EXPECT_EQ(box->margin, (std::array<double, 4>{5, 10, 5, 10}));
  EXPECT_EQ(box->border, (std::array<double, 4>{1, 1, 1, 1}));
  EXPECT_EQ(box->padding, (std::array<double, 4>{0, 9, 4, 0}));
  EXPECT_FALSE(ReadBox(Json::object()));
  EXPECT_FALSE(ReadBox({{"model", {{"margin", {1, 2}}}}}));
}

}  // namespace
}  // namespace t1000
