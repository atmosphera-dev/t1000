// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/tree.h"

#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <vector>

#include "page_builder.h"

namespace t1000 {
namespace {

using Outcome = PageTree::Outcome;

Element ShowFrame(int32_t id, const std::string& frame) {
  return Make(id, "iframe").With([&](PageNode& node) {
    node.child_frame = frame;
  });
}

// The names below |place|, in order: "a(b c)".
std::string Outline(const PageTree& tree, const NodePlace& place) {
  if (!place) {
    return "nothing";
  }
  std::string inside;
  for (const NodePlace& child : tree.ChildrenOf(place)) {
    inside += (inside.empty() ? "" : " ") + Outline(tree, child);
  }
  const std::string& name =
      place.node->name.empty() ? place.node->role : place.node->name;
  return inside.empty() ? name : name + "(" + inside + ")";
}

std::string Outline(const PageTree& tree) {
  return Outline(tree, tree.Root());
}

PageFrame MainFrame(const std::string& name = "a") {
  return MakeFrame("main",
                   Make(1, "rootWebArea", "root", {Make(2, "button", name)}));
}

class PageTreeTest : public testing::Test {
 protected:
  void SetUp() override {
    EXPECT_FALSE(tree_.Root());
    ASSERT_EQ(tree_.Apply(WholePage(5, {MainFrame()})), Outcome::kApplied);
    ASSERT_EQ(Outline(tree_), "root(a)");
  }

  // Applies a complete update with this frame alone, which must not fit.
  void ExpectRejected(const PageFrame& frame) {
    EXPECT_EQ(tree_.Apply(WholePage(6, {frame})), Outcome::kDoesNotFit);
    EXPECT_TRUE(tree_.stale());
    EXPECT_EQ(Outline(tree_), "root(a)") << "the last good state stays";
  }

  void ExpectRejected(const PageUpdate& update) {
    EXPECT_EQ(tree_.Apply(update), Outcome::kDoesNotFit);
    EXPECT_TRUE(tree_.stale());
    EXPECT_EQ(Outline(tree_), "root(a)") << "the last good state stays";
  }

  PageTree tree_;
};

TEST(EmptyPageTreeTest, StartsWithACompleteUpdate) {
  PageTree tree;
  EXPECT_FALSE(tree.Root());
  EXPECT_FALSE(tree.Focused());
  EXPECT_EQ(tree.Apply(PageChange(1, {MainFrame()})), Outcome::kDoesNotFit);
  EXPECT_FALSE(tree.Root());
  EXPECT_EQ(tree.Apply(WholePage(2, {MainFrame()})), Outcome::kApplied);
  EXPECT_EQ(Outline(tree), "root(a)");
}

TEST_F(PageTreeTest, ACompleteUpdateReplacesEverything) {
  PageUpdate update =
      WholePage(9, {MakeFrame("other", Make(1, "rootWebArea", "new"))});
  update.main_frame = "other";
  update.document = 2;
  update.geometry = 7;
  EXPECT_EQ(tree_.Apply(update), Outcome::kApplied);
  EXPECT_EQ(Outline(tree_), "new");
  EXPECT_EQ(tree_.document(), 2u);
  EXPECT_EQ(tree_.geometry(), 7u);
  EXPECT_FALSE(tree_.FindFrame("main"));
}

TEST_F(PageTreeTest, HasNoRootWhileThePageIsBetweenDocuments) {
  EXPECT_EQ(tree_.Apply(WholePage(6, {})), Outcome::kApplied);
  EXPECT_FALSE(tree_.Root());
  EXPECT_FALSE(tree_.stale());
}

// One whose main frame and root have these IDs.
PageUpdate PageWithRoot(uint64_t sequence,
                        uint64_t document,
                        const std::string& frame,
                        int32_t root) {
  PageUpdate update =
      WholePage(sequence, {MakeFrame(frame, Make(root, "rootWebArea"))});
  update.main_frame = frame;
  update.document = document;
  return update;
}

TEST_F(PageTreeTest, APageThatGoesOnKeepsItsFirstNumber) {
  PageTree tree;
  tree.Apply(PageWithRoot(1, 5, "a", 13));
  EXPECT_EQ(tree.first_document(), 5u);
  // As Alloy tells of a download: first nothing, then the end, then the page.
  PageUpdate nothing = PageWithRoot(2, 6, "a", 13);
  nothing.frames.clear();
  tree.Apply(nothing);
  EXPECT_EQ(tree.first_document(), 5u);
  tree.NavigationEndedAs(6);
  tree.Apply(PageWithRoot(3, 6, "a", 13));
  EXPECT_EQ(tree.document(), 6u);
  EXPECT_EQ(tree.first_document(), 5u);
  tree.Apply(PageWithRoot(4, 6, "a", 13));
  EXPECT_EQ(tree.first_document(), 5u);
  // Each of these makes it another page: no such end, another frame, another
  // root.
  tree.Apply(PageWithRoot(5, 7, "a", 13));
  EXPECT_EQ(tree.first_document(), 7u);
  tree.NavigationEndedAs(8);
  tree.Apply(PageWithRoot(6, 8, "b", 13));
  EXPECT_EQ(tree.first_document(), 8u);
  tree.NavigationEndedAs(9);
  tree.Apply(PageWithRoot(7, 9, "b", 29));
  EXPECT_EQ(tree.first_document(), 9u);
}

// The end of a slow navigation comes long after the page got its number.
TEST_F(PageTreeTest, ThePageGoesOnAlsoIfTheEndComesLater) {
  PageTree tree;
  tree.Apply(PageWithRoot(1, 5, "a", 13));
  tree.Apply(PageWithRoot(2, 6, "a", 13));
  EXPECT_EQ(tree.first_document(), 6u);
  tree.Apply(PageWithRoot(3, 6, "a", 13));
  tree.NavigationEndedAs(6);
  EXPECT_EQ(tree.first_document(), 5u);
  tree.Apply(PageWithRoot(4, 7, "a", 13));
  tree.NavigationEndedAs(7);
  EXPECT_EQ(tree.first_document(), 5u);
  // Another page that was stopped while it loaded. The one before was still
  // there when it began.
  tree.Apply(PageWithRoot(5, 8, "a", 13));
  tree.Apply(PageWithRoot(6, 8, "b", 13));
  tree.NavigationEndedAs(8);
  EXPECT_EQ(tree.first_document(), 8u);
  // The end of another one says nothing about this page.
  tree.Apply(PageWithRoot(7, 9, "b", 13));
  tree.NavigationEndedAs(8);
  EXPECT_EQ(tree.first_document(), 9u);
}

TEST_F(PageTreeTest, AChangeReplacesAddsAndRemovesFrames) {
  const auto host =
      MakeFrame("main", Make(1, "rootWebArea", "root",
                             {ShowFrame(2, "one"), ShowFrame(3, "two")}));
  EXPECT_EQ(
      tree_.Apply(PageChange(
          6, {host, MakeFrame("one", Make(1, "rootWebArea", "first"), "main"),
              MakeFrame("two", Make(1, "rootWebArea", "second"), "main")})),
      Outcome::kApplied);
  EXPECT_EQ(Outline(tree_), "root(iframe(first) iframe(second))");
  EXPECT_EQ(tree_.Apply(PageChange(
                7, {MakeFrame("one", Make(1, "rootWebArea", "again"), "main")},
                {"two"})),
            Outcome::kApplied);
  EXPECT_EQ(Outline(tree_), "root(iframe(again) iframe)");
}

TEST_F(PageTreeTest, FramesInsideFramesFindTheirWayBack) {
  ASSERT_EQ(
      tree_.Apply(WholePage(
          6, {MakeFrame("main",
                        Make(1, "rootWebArea", "root", {ShowFrame(2, "one")})),
              MakeFrame("one",
                        Make(1, "rootWebArea", "middle", {ShowFrame(4, "two")}),
                        "main"),
              MakeFrame(
                  "two",
                  Make(1, "rootWebArea", "inner", {Make(9, "button", "deep")}),
                  "one")})),
      Outcome::kApplied);
  std::string path;
  for (NodePlace place = tree_.Find("two", 9); place;
       place = tree_.ParentOf(place)) {
    path += place.frame->id + std::to_string(place.node->id) + " ";
  }
  EXPECT_EQ(path, "two9 two1 one4 one1 main2 main1 ");
}

TEST_F(PageTreeTest, AFrameMayComeBeforeItsPlace) {
  const auto inner = MakeFrame("one", Make(1, "rootWebArea", "inner"), "main");
  EXPECT_EQ(tree_.Apply(PageChange(6, {inner})), Outcome::kApplied);
  EXPECT_EQ(Outline(tree_), "root(a)");
  EXPECT_EQ(tree_.Apply(PageChange(
                7, {MakeFrame("main", Make(1, "rootWebArea", "root",
                                           {ShowFrame(2, "one")}))})),
            Outcome::kApplied);
  EXPECT_EQ(Outline(tree_), "root(iframe(inner))");
}

TEST_F(PageTreeTest, IgnoresAnOldUpdate) {
  EXPECT_EQ(tree_.Apply(WholePage(5, {MainFrame("old")})), Outcome::kIgnored);
  EXPECT_EQ(tree_.Apply(PageChange(4, {MainFrame("old")})), Outcome::kIgnored);
  EXPECT_EQ(Outline(tree_), "root(a)");
  EXPECT_FALSE(tree_.stale());
}

TEST_F(PageTreeTest, AGapMakesItStaleUntilACompleteUpdate) {
  ExpectRejected(PageChange(7, {MainFrame("b")}));
  EXPECT_EQ(tree_.Apply(PageChange(8, {MainFrame("c")})), Outcome::kIgnored);
  EXPECT_EQ(Outline(tree_), "root(a)");
  EXPECT_TRUE(tree_.stale());
  EXPECT_EQ(tree_.Apply(WholePage(9, {MainFrame("d")})), Outcome::kApplied);
  EXPECT_EQ(Outline(tree_), "root(d)");
  EXPECT_FALSE(tree_.stale());
  EXPECT_EQ(tree_.Apply(PageChange(10, {MainFrame("e")})), Outcome::kApplied);
}

TEST_F(PageTreeTest, ALostUpdateMakesItStale) {
  tree_.MarkStale();
  EXPECT_TRUE(tree_.stale());
  EXPECT_EQ(tree_.Apply(PageChange(6, {MainFrame("b")})), Outcome::kIgnored);
  EXPECT_EQ(tree_.Apply(WholePage(7, {MainFrame("c")})), Outcome::kApplied);
  EXPECT_FALSE(tree_.stale());
}

TEST_F(PageTreeTest, RejectsAFrameWithoutItsRoot) {
  PageFrame frame = MainFrame("b");
  frame.root = 77;
  ExpectRejected(frame);
}

TEST_F(PageTreeTest, RejectsAMissingNode) {
  PageFrame frame = MainFrame("b");
  frame.nodes.pop_back();
  ExpectRejected(frame);
}

TEST_F(PageTreeTest, RejectsANodeWithoutAParent) {
  PageFrame frame = MainFrame("b");
  frame.nodes.push_back(Make(3, "button").node);
  ExpectRejected(frame);
}

TEST_F(PageTreeTest, RejectsANodeWithTwoParents) {
  PageFrame frame =
      MakeFrame("main", Make(1, "rootWebArea", "root",
                             {Make(2, "group", "", {Make(3, "button")})}));
  frame.nodes[0].children.push_back(3);
  ExpectRejected(frame);
}

TEST_F(PageTreeTest, RejectsTheSameNodeTwice) {
  PageFrame frame = MainFrame("b");
  frame.nodes.push_back(frame.nodes.back());
  ExpectRejected(frame);
}

TEST_F(PageTreeTest, RejectsANodeWithoutAnId) {
  ExpectRejected(
      MakeFrame("main", Make(1, "rootWebArea", "root", {Make(0, "button")})));
}

TEST_F(PageTreeTest, RejectsNodesInACircle) {
  PageFrame frame = MainFrame("b");
  PageNode one = Make(3, "group").node;
  PageNode other = Make(4, "group").node;
  one.children = {4};
  other.children = {3};
  frame.nodes.push_back(one);
  frame.nodes.push_back(other);
  ExpectRejected(frame);
}

TEST_F(PageTreeTest, RejectsARootInsideTheTree) {
  PageFrame frame = MainFrame("b");
  frame.nodes.back().children = {1};
  ExpectRejected(frame);
}

TEST_F(PageTreeTest, RejectsTheSameFrameTwice) {
  ExpectRejected(WholePage(6, {MainFrame("b"), MainFrame("c")}));
}

TEST_F(PageTreeTest, RejectsAFrameShownTwice) {
  ExpectRejected(WholePage(
      6, {MakeFrame("main", Make(1, "rootWebArea", "root",
                                 {ShowFrame(2, "one"), ShowFrame(3, "one")})),
          MakeFrame("one", Make(1, "rootWebArea"), "main")}));
}

TEST_F(PageTreeTest, RejectsAFrameShownByAnotherThanItsParent) {
  ExpectRejected(WholePage(
      6,
      {MakeFrame("main", Make(1, "rootWebArea", "root", {ShowFrame(2, "one")})),
       MakeFrame("one", Make(1, "rootWebArea"), "elsewhere")}));
}

TEST_F(PageTreeTest, RejectsFramesInsideEachOther) {
  ExpectRejected(WholePage(
      6, {MainFrame(),
          MakeFrame("one", Make(1, "rootWebArea", "", {ShowFrame(2, "two")}),
                    "two"),
          MakeFrame("two", Make(1, "rootWebArea", "", {ShowFrame(2, "one")}),
                    "one")}));
}

TEST_F(PageTreeTest, OnlyTheMainFrameTellsWhereTheFocusIs) {
  PageFrame main =
      MakeFrame("main", Make(1, "rootWebArea", "root",
                             {Make(2, "button", "here"), ShowFrame(3, "one")}));
  main.focus = 2;
  PageFrame inner = MakeFrame(
      "one", Make(1, "rootWebArea", "", {Make(5, "button", "there")}), "main");
  inner.focus = 5;
  PageUpdate update = WholePage(6, {main, inner});
  ASSERT_EQ(tree_.Apply(update), Outcome::kApplied);
  EXPECT_FALSE(tree_.Focused()) << "the view does not have the focus";
  update.sequence = 7;
  update.focused = true;
  ASSERT_EQ(tree_.Apply(update), Outcome::kApplied);
  ASSERT_TRUE(tree_.Focused());
  EXPECT_EQ(tree_.Focused().node->name, "here");
  update.sequence = 8;
  update.frames[0].focused_frame = "one";
  ASSERT_EQ(tree_.Apply(update), Outcome::kApplied);
  EXPECT_EQ(tree_.Focused().node->name, "there");
}

TEST_F(PageTreeTest, TakesAPageOfTwentyThousandNodes) {
  constexpr int kNodes = 20000;
  Element list = Make(2, "list");
  for (int id = 3; id <= kNodes; ++id) {
    list.inside.push_back(Make(id, "listItem"));
  }
  ASSERT_EQ(tree_.Apply(WholePage(
                6, {MakeFrame("main", Make(1, "rootWebArea", "", {list}))})),
            Outcome::kApplied);
  EXPECT_EQ(tree_.ParentOf(tree_.Find("main", kNodes)).node->id, 2);
}

TEST_F(PageTreeTest, TakesAVeryDeepPage) {
  PageFrame frame;
  frame.id = "main";
  frame.root = 1;
  for (int id = 1; id <= 20000; ++id) {
    frame.nodes.push_back(Make(id, "genericContainer").node);
    if (id < 20000) {
      frame.nodes.back().children = {id + 1};
    }
  }
  EXPECT_EQ(tree_.Apply(WholePage(6, {frame})), Outcome::kApplied);
}

}  // namespace
}  // namespace t1000
