// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/refs.h"

#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "page/snapshot.h"
#include "page_builder.h"

namespace t1000 {
namespace {

class ElementRefsTest : public testing::Test {
 protected:
  void SetUp() override { Send(WholePage(1, {Page({"save", "cancel"})})); }

  // Buttons with the IDs 2, 3 and so on.
  static PageFrame Page(const std::vector<std::string>& buttons) {
    Element root = Make(1, "rootWebArea");
    int32_t id = 2;
    for (const std::string& name : buttons) {
      root.inside.push_back(Make(id++, "button", name));
    }
    return MakeFrame("main", root);
  }

  // As Alloy does after a change of the view's size.
  static PageFrame DescribedAnew(PageFrame frame) {
    frame.incarnation += 1;
    uint64_t incarnation = 100;
    for (PageNode& node : frame.nodes) {
      node.incarnation = incarnation++;
    }
    return frame;
  }

  void Send(PageUpdate update) {
    ASSERT_EQ(tree_.Apply(std::move(update)), PageTree::Outcome::kApplied);
    refs_.Follow(tree_);
  }

  // Tells somebody about the element.
  std::string RefFor(int32_t node) { return Tell(tree_.Find("main", node)); }
  std::string Tell(const NodePlace& place) {
    std::string ref = refs_.RefFor(tree_, place);
    refs_.Told(tree_, ref);
    return ref;
  }

  // The name of the element, "stale" or "unknown".
  std::string Resolve(const std::string& ref) {
    const RefResult result = refs_.Resolve(tree_, ref);
    switch (result.state) {
      case RefState::kFound:
        return result.place.node->name;
      case RefState::kStale:
        return "stale";
      case RefState::kUnknown:
        break;
    }
    return "unknown";
  }

  PageTree tree_;
  ElementRefs refs_;
};

TEST_F(ElementRefsTest, AnElementKeepsItsReference) {
  EXPECT_EQ(RefFor(2), "e1");
  EXPECT_EQ(RefFor(3), "e2");
  EXPECT_EQ(RefFor(2), "e1");
  Send(PageChange(2, {Page({"saved", "cancel"})}));
  EXPECT_EQ(Resolve("e1"), "saved");
  EXPECT_EQ(RefFor(2), "e1");
  Send(WholePage(3, {Page({"again", "cancel"})}));
  EXPECT_EQ(Resolve("e1"), "again");
}

TEST_F(ElementRefsTest, KnowsWhatItNeverGaveOut) {
  RefFor(2);
  for (const char* const ref : {"e2", "e0", "e01", "e", "", "1", "e1x", "E1",
                                "e-1", "e99999999999999999999"}) {
    EXPECT_EQ(Resolve(ref), "unknown") << ref;
  }
}

TEST_F(ElementRefsTest, AGoneElementIsStaleForever) {
  const std::string cancel = RefFor(3);
  Send(PageChange(2, {Page({"save"})}));
  EXPECT_EQ(Resolve(cancel), "stale");
  PageFrame page = Page({"save", "another"});
  page.nodes.back().incarnation = 2;
  Send(PageChange(3, {page}));
  EXPECT_EQ(Resolve(cancel), "stale");
  EXPECT_EQ(RefFor(3), "e2") << "a new element has a new reference";
}

TEST_F(ElementRefsTest, LooksUpCausesOnlyForIssuedReferences) {
  RefFor(2);
  refs_.Navigated(RefCause::kReload, refs_.last_number() + 1);
  const ElementRefs& recorded = refs_;
  EXPECT_EQ(recorded.CauseOf("e1"), RefCause::kReload);
  for (const char* const ref :
       {"", "e", "e0", "e01", "1", "E1", "e-1", "e1x", "e2", "e999",
        "e18446744073709551615", "e99999999999999999999"}) {
    EXPECT_EQ(recorded.CauseOf(ref), RefCause::kElement) << ref;
  }
}

TEST_F(ElementRefsTest, FindsAConfirmedCauseWhileTheOldTreeIsRetained) {
  const std::string before = RefFor(2);
  const uint64_t through = refs_.last_number();
  const std::string later = RefFor(3);
  refs_.Navigated(RefCause::kReload, through);
  EXPECT_EQ(refs_.Resolve(tree_, before).state, RefState::kFound);
  EXPECT_EQ(refs_.CauseOf(before), RefCause::kReload);
  EXPECT_EQ(refs_.Resolve(tree_, later).state, RefState::kFound);
  EXPECT_EQ(refs_.CauseOf(later), RefCause::kElement);
  EXPECT_EQ(RefFor(2), before) << "looking up a cause does not mutate refs";
  PageUpdate next = WholePage(2, {Page({"new"})});
  next.document = 2;
  Send(next);
  EXPECT_EQ(refs_.CauseOf(before), RefCause::kReload);
  EXPECT_EQ(refs_.CauseOf(later), RefCause::kPage);
  EXPECT_EQ(refs_.CauseOf(RefFor(2)), RefCause::kElement);
}

TEST_F(ElementRefsTest, AnotherElementWithTheSameIdIsNotMeant) {
  const std::string cancel = RefFor(3);
  PageFrame page = Page({"save", "another"});
  page.nodes.back().incarnation = 2;
  Send(PageChange(2, {page}));
  EXPECT_EQ(Resolve(cancel), "stale");
  Send(PageChange(3, {Page({"save", "cancel"})}));
  EXPECT_EQ(Resolve(cancel), "stale") << "even if the old one seems to be back";
}

TEST_F(ElementRefsTest, AnotherDocumentMakesAllStale) {
  const std::string save = RefFor(2);
  PageUpdate update = WholePage(2, {Page({"save"})});
  update.document = 2;
  Send(update);
  EXPECT_EQ(Resolve(save), "stale");
  EXPECT_EQ(RefFor(2), "e2");
}

TEST_F(ElementRefsTest,
       RecordsConfirmedMovesOnlyForReferencesBeforeTheRequest) {
  const std::string before = RefFor(2);
  const uint64_t through = refs_.last_number();
  PageUpdate next = WholePage(2, {Page({"new"})});
  next.document = 2;
  Send(next);
  EXPECT_EQ(refs_.Resolve(tree_, before).cause, RefCause::kPage);
  const std::string current = RefFor(2);
  refs_.Navigated(RefCause::kHistory, through);
  EXPECT_EQ(refs_.Resolve(tree_, before).cause, RefCause::kHistory);
  EXPECT_EQ(Resolve(current), "new");
  PageUpdate removed = PageChange(3, {Page({})});
  removed.document = 2;
  Send(removed);
  EXPECT_EQ(refs_.Resolve(tree_, current).cause, RefCause::kElement);
}

TEST_F(ElementRefsTest, TellsAReloadFromAnElementBeingRemoved) {
  const std::string before = RefFor(2);
  const uint64_t through = refs_.last_number();
  PageUpdate next = WholePage(2, {Page({"new"})});
  next.document = 2;
  Send(next);
  refs_.Navigated(RefCause::kReload, through);
  EXPECT_EQ(refs_.Resolve(tree_, before).cause, RefCause::kReload);
}

TEST_F(ElementRefsTest, RecordsAForwardMoveAsForward) {
  const std::string before = RefFor(2);
  const uint64_t through = refs_.last_number();
  PageUpdate next = WholePage(2, {Page({"new"})});
  next.document = 2;
  Send(next);
  refs_.Navigated(RefCause::kForward, through);
  EXPECT_EQ(refs_.Resolve(tree_, before).cause, RefCause::kForward);
}

TEST_F(ElementRefsTest, SurvivesThatThePageIsDescribedAnew) {
  const std::string save = RefFor(2);
  const std::string cancel = RefFor(3);
  Send(WholePage(2, {}));
  EXPECT_EQ(Resolve(save), "stale") << "nothing is there at the moment";
  Send(PageChange(3, {DescribedAnew(Page({"save"}))}));
  EXPECT_EQ(Resolve(save), "save");
  EXPECT_EQ(Resolve(cancel), "stale");
  EXPECT_EQ(RefFor(2), save);
}

TEST_F(ElementRefsTest, OnlyIdsOfTheDocumentSurviveThat) {
  Element root = Make(1, "rootWebArea", "", {Make(-5, "button", "made up")});
  Send(PageChange(2, {MakeFrame("main", root)}));
  const std::string made_up = RefFor(-5);
  EXPECT_EQ(Resolve(made_up), "made up");
  Send(PageChange(3, {DescribedAnew(MakeFrame("main", root))}));
  EXPECT_EQ(Resolve(made_up), "stale");
}

TEST_F(ElementRefsTest, AnotherRoleIsAnotherElementThen) {
  const std::string save = RefFor(2);
  PageFrame page = DescribedAnew(Page({"save"}));
  page.nodes.back().role = "link";
  Send(WholePage(2, {page}));
  EXPECT_EQ(Resolve(save), "stale");
}

TEST_F(ElementRefsTest, TellsFramesApart) {
  Element host = Make(5, "iframe");
  host.node.child_frame = "inner";
  const auto main = MakeFrame(
      "main", Make(1, "rootWebArea", "", {Make(2, "button", "outer"), host}));
  const auto inner = MakeFrame(
      "inner", Make(1, "rootWebArea", "", {Make(2, "button", "inner")}),
      "main");
  Send(WholePage(2, {main, inner}));
  const std::string outside = RefFor(2);
  const std::string inside = Tell(tree_.Find("inner", 2));
  EXPECT_NE(outside, inside);
  EXPECT_EQ(Resolve(inside), "inner");
  Send(PageChange(3, {}, {"inner"}));
  EXPECT_EQ(Resolve(inside), "stale");
  EXPECT_EQ(Resolve(outside), "outer");
}

TEST_F(ElementRefsTest, KnowsWhetherAnElementLooksAsWhenItWasTold) {
  const std::string ref = RefFor(2);
  const auto changed = [&] { return refs_.Resolve(tree_, ref).changed; };
  EXPECT_FALSE(changed());
  Send(WholePage(2, {DescribedAnew(Page({"save", "stop"}))}));
  EXPECT_FALSE(changed()) << "another one did";
  Send(WholePage(3, {Page({"saved", "stop"})}));
  EXPECT_TRUE(changed());
  RefFor(2);
  EXPECT_FALSE(changed());
  PageFrame page = Page({"saved", "stop"});
  uint64_t sequence = 4;
  const auto change = [&](const std::function<void(PageNode&)>& action) {
    action(page.nodes[1]);
    Send(WholePage(sequence++, {page}));
    const bool noticed = changed();
    RefFor(2);
    return noticed;
  };
  EXPECT_TRUE(change(
      [](PageNode& node) { node.restriction = Restriction::kDisabled; }));
  EXPECT_TRUE(change([](PageNode& node) { node.placeholder = "Name"; }));
  EXPECT_TRUE(change([](PageNode& node) { node.scrollable = true; }));
  EXPECT_TRUE(change([](PageNode& node) { node.level = 2; }));
  EXPECT_TRUE(change([](PageNode& node) { node.role = "link"; }));
  EXPECT_FALSE(change([](PageNode&) {}));
}

TEST_F(ElementRefsTest, SeesAnotherTextInsideAsAChange) {
  const auto page = [](const std::string& text) {
    Element span =
        Make(3, "genericContainer", "", {Make(4, "staticText", text)});
    span.node.ignored = true;
    return MakeFrame("main", Make(1, "rootWebArea", "",
                                  {Make(2, "genericContainer", "", {span}),
                                   Make(5, "staticText", "Outside")}));
  };
  Send(WholePage(2, {page("Buy")}));
  const std::string ref = RefFor(2);
  Send(PageChange(3, {page("Buy")}));
  EXPECT_FALSE(refs_.Resolve(tree_, ref).changed);
  Send(PageChange(4, {page("Sold")}));
  EXPECT_TRUE(refs_.Resolve(tree_, ref).changed);
  // Naming it is not telling anybody about it.
  EXPECT_EQ(refs_.RefFor(tree_, tree_.Find("main", 2)), ref);
  EXPECT_TRUE(refs_.Resolve(tree_, ref).changed);
}

// What the line of a snapshot tells and what counts as a change agree.
TEST_F(ElementRefsTest, SeesWhatIsToldOnTheLineOfAControlAsAChange) {
  const auto button = [](Element inside) {
    return MakeFrame("main",
                     Make(1, "rootWebArea", "",
                          {Make(2, "button", "Buy", {std::move(inside)})}));
  };
  const auto text = [](const std::string& role) {
    return [role](const std::string& words) {
      return Make(3, role, "", {Make(4, "staticText", words)});
    };
  };
  const auto name = [](const std::string& role) {
    return [role](const std::string& words) { return Make(3, role, words); };
  };
  uint64_t sequence = 2;
  for (const std::function<Element(const std::string&)>& inside :
       {std::function<Element(const std::string&)>(text("genericContainer")),
        {text("heading")},
        {text("list")},
        {name("image")},
        {name("heading")}}) {
    Send(WholePage(sequence++, {button(inside("10 USD"))}));
    const std::string ref = RefFor(2);
    const std::string before =
        DescribeElement(tree_, tree_.Find("main", 2), refs_);
    EXPECT_NE(before.find("10 USD"), std::string::npos) << before;
    Send(WholePage(sequence++, {button(inside("10 USD"))}));
    EXPECT_FALSE(refs_.Resolve(tree_, ref).changed) << before;
    Send(WholePage(sequence++, {button(inside("20 USD"))}));
    EXPECT_TRUE(refs_.Resolve(tree_, ref).changed) << before;
  }
}

TEST_F(ElementRefsTest, WhatTheNameOfAControlSaysIsNoChange) {
  const auto link = [](const std::string& role, const std::string& words) {
    return MakeFrame(
        "main", Make(1, "rootWebArea", "",
                     {Make(2, "link", "Buy now", {Make(3, role, words)})}));
  };
  uint64_t sequence = 2;
  for (const std::string role : {"image", "staticText"}) {
    Send(WholePage(sequence++, {link(role, "Buy")}));
    const std::string ref = RefFor(2);
    const std::string before =
        DescribeElement(tree_, tree_.Find("main", 2), refs_);
    Send(WholePage(sequence++, {link(role, "now")}));
    EXPECT_FALSE(refs_.Resolve(tree_, ref).changed) << role;
    // This counts as telling somebody.
    EXPECT_EQ(DescribeElement(tree_, tree_.Find("main", 2), refs_), before);
    Send(WholePage(sequence++, {link(role, "10 USD")}));
    EXPECT_TRUE(refs_.Resolve(tree_, ref).changed) << role;
  }
}

// Each piece of it may be in the name, and the whole is not.
TEST_F(ElementRefsTest, SeesAChangeOfATextInPieces) {
  const auto text = [](int32_t id, const std::string& words) {
    return Make(id, "staticText", words);
  };
  const auto link = [](std::vector<Element> inside) {
    return MakeFrame(
        "main", Make(1, "rootWebArea", "",
                     {Make(2, "link", "Buy for 19.99", std::move(inside))}));
  };
  using Pieces = std::function<std::vector<Element>(const std::string&)>;
  uint64_t sequence = 2;
  for (const Pieces& pieces :
       {Pieces([&](const std::string& start) {
          return std::vector<Element>{text(3, start), text(4, ".99")};
        }),
        Pieces([&](const std::string& start) {
          return std::vector<Element>{
              Make(5, "genericContainer", "", {text(3, start)}),
              Make(6, "image").With([](PageNode& node) {
                node.ignored = true;
              }),
              Make(7, "genericContainer", "", {text(4, ".99")})};
        })}) {
    Send(WholePage(sequence++, {link(pieces("19"))}));
    const std::string ref = RefFor(2);
    const std::string before =
        DescribeElement(tree_, tree_.Find("main", 2), refs_);
    EXPECT_EQ(before.find("99.99"), std::string::npos) << before;
    Send(WholePage(sequence++, {link(pieces("99"))}));
    EXPECT_TRUE(refs_.Resolve(tree_, ref).changed);
    const std::string after =
        DescribeElement(tree_, tree_.Find("main", 2), refs_);
    EXPECT_NE(after.find("99.99"), std::string::npos) << after;
  }
}

// Pieces on lines of their own are told one by one.
TEST_F(ElementRefsTest, LinesThatTheNameOfAControlSaysAreNoChange) {
  const auto link = [](const std::string& words) {
    const auto line = [](int32_t id, const std::string& text) {
      return Make(id, "genericContainer", "",
                  {Make(id + 1, "staticText", text)})
          .With([](PageNode& node) { node.breaks_line = true; });
    };
    return MakeFrame("main", Make(1, "rootWebArea", "",
                                  {Make(2, "link", "Buy now",
                                        {line(3, words), line(5, "10 USD")})}));
  };
  Send(WholePage(2, {link("Buy")}));
  const std::string ref = RefFor(2);
  const std::string before =
      DescribeElement(tree_, tree_.Find("main", 2), refs_);
  Send(WholePage(3, {link("now")}));
  EXPECT_FALSE(refs_.Resolve(tree_, ref).changed);
  EXPECT_EQ(DescribeElement(tree_, tree_.Find("main", 2), refs_), before);
}

TEST_F(ElementRefsTest, AControlInsideOfAnotherIsNoChangeOfThat) {
  const auto page = [](const std::string& words) {
    return MakeFrame("main",
                     Make(1, "rootWebArea", "",
                          {Make(2, "tab", "Mail",
                                {Make(3, "button", words,
                                      {Make(4, "staticText", words)})})}));
  };
  Send(WholePage(2, {page("Close")}));
  const std::string ref = RefFor(2);
  Send(WholePage(3, {page("Pin")}));
  EXPECT_FALSE(refs_.Resolve(tree_, ref).changed);
}

}  // namespace
}  // namespace t1000
