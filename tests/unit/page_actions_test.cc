// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/actions.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

#include "page_builder.h"
#include "print_input.h"

namespace t1000 {
namespace {

using Strings = std::vector<std::string>;

class PageActionsTest : public testing::Test {
 protected:
  void Load(std::vector<Element> elements) {
    Element root = Make(1, "rootWebArea", "", std::move(elements));
    root.node.bounds = PageRect{0, 0, 800, 600};
    PageUpdate update = WholePage(++sequence_, {MakeFrame("main", root)});
    update.geometry = 7;
    ASSERT_EQ(tree_.Apply(std::move(update)), PageTree::Outcome::kApplied);
  }

  // An element with ID 2 and these states and actions.
  static Element Some(const std::string& role,
                      const Strings& states = {},
                      const Strings& actions = {}) {
    return Make(2, role, "Name").With([&](PageNode& node) {
      node.states = states;
      node.actions = actions;
    });
  }

  // What is sent, or "nothing", or the reason why it cannot be done.
  std::string Act(const Element& element, ElementOperation operation) {
    Load({element});
    const StepResult result =
        ActOn(tree_, tree_.Find("main", element.node.id), operation);
    if (std::holds_alternative<NothingToDo>(result)) {
      return "nothing";
    }
    if (const auto* const failed = std::get_if<InputResult>(&result)) {
      return failed->detail;
    }
    EXPECT_EQ(std::get<SendIt>(result).geometry, 7u);
    return Describe(std::get<SendIt>(result).input);
  }

  std::string Act(const Element& element, ElementAction action) {
    return Act(element, ElementOperation{"", action, "", {}});
  }

  uint64_t sequence_ = 0;
  PageTree tree_;
};

TEST_F(PageActionsTest, KnowsWhenKeysFollow) {
  Load({Some("textField", {"editable"}), Make(3, "button", "Send")});
  const NodePlace field = tree_.Find("main", 2);
  const NodePlace button = tree_.Find("main", 3);
  EXPECT_TRUE(PreparesForKeys(field, ElementAction::kPress));
  EXPECT_FALSE(PreparesForKeys(button, ElementAction::kPress));
  EXPECT_TRUE(PreparesForKeys(button, ElementAction::kFocus));
  EXPECT_FALSE(PreparesForKeys(field, ElementAction::kSetValue));
}

TEST_F(PageActionsTest, KnowsWhereKeysGo) {
  const auto focus = [this](int32_t node) {
    Element root =
        Make(1, "rootWebArea", "",
             {Make(2, "textField", "Editor", {Make(4, "paragraph", "")}),
              Make(3, "button", "Send")});
    PageUpdate update = WholePage(++sequence_, {MakeFrame("main", root)});
    update.focused = true;
    update.frames[0].focus = node;
    ASSERT_EQ(tree_.Apply(std::move(update)), PageTree::Outcome::kApplied);
  };
  const auto has_focus = [this](int32_t node) {
    return HasFocus(tree_, tree_.Find("main", node));
  };
  focus(2);
  EXPECT_TRUE(has_focus(2));
  EXPECT_FALSE(has_focus(3));
  focus(4);
  EXPECT_TRUE(has_focus(2)) << "something in it has it";
  focus(1);
  EXPECT_FALSE(has_focus(2)) << "the page around it has it";
}

TEST_F(PageActionsTest, MeansOneExactNode) {
  Load({Some("button")});
  const StepResult result = ActOn(tree_, tree_.Find("main", 2), {});
  const auto input = std::get<ElementInput>(std::get<SendIt>(result).input);
  EXPECT_EQ(input.frame, "main");
  EXPECT_EQ(input.frame_incarnation, 1u);
  EXPECT_EQ(input.node, 2);
  EXPECT_EQ(input.node_incarnation, 1u);
}

TEST_F(PageActionsTest, PressesAnythingThatIsNotDisabled) {
  EXPECT_EQ(Act(Some("button"), ElementAction::kPress), "default main/2");
  Element disabled = Some("button");
  disabled.node.restriction = Restriction::kDisabled;
  EXPECT_EQ(Act(disabled, ElementAction::kPress), "it is disabled");
}

TEST_F(PageActionsTest, FocusesWhatCanHaveTheFocus) {
  EXPECT_EQ(Act(Some("button", {"focusable"}), ElementAction::kFocus),
            "focus main/2");
  EXPECT_EQ(Act(Some("paragraph"), ElementAction::kFocus),
            "it cannot have the focus");
}

TEST_F(PageActionsTest, SetsAValueWhereThereIsOne) {
  const ElementOperation set = {"", ElementAction::kSetValue, "new", {}};
  EXPECT_EQ(Act(Some("textField", {"editable"}), set), "set-value main/2 new");
  EXPECT_EQ(Act(Some("slider", {}, {"setValue"}), set), "set-value main/2 new");
  EXPECT_EQ(Act(Some("button"), set), "it holds no value that can be set");
  EXPECT_EQ(Act(Some("comboBoxSelect", {}, {"setValue"}), set),
            "its value is one of its options");
  Element fixed = Some("textField", {"editable"});
  fixed.node.restriction = Restriction::kReadOnly;
  EXPECT_EQ(Act(fixed, set), "it is read-only");
}

TEST_F(PageActionsTest, SelectsTextInUnitsOfThePage) {
  Element field = Some("textField", {"editable"});
  field.node.value = "a\U0001F600b";
  const auto select = [&](std::optional<TextRange> range) {
    Load({field});
    return ActOn(tree_, tree_.Find("main", 2),
                 {"", ElementAction::kSelectText, "", range});
  };
  const auto part =
      std::get<ElementInput>(std::get<SendIt>(select(TextRange{1, 3})).input);
  EXPECT_EQ(part.selection_start, 1);
  EXPECT_EQ(part.selection_end, 3);
  for (const TextRange bad :
       {TextRange{-1, 2}, TextRange{3, 2}, TextRange{0, 5}}) {
    EXPECT_EQ(std::get<InputResult>(select(bad)).error, InputError::kBadInput);
  }
  const Element editor =
      Some("genericContainer", {"editable", "richlyEditable"});
  EXPECT_EQ(Act(editor, {"", ElementAction::kSelectText, "", TextRange{0, 1}}),
            "parts can be selected in plain text fields only");
  EXPECT_EQ(Act(editor, ElementAction::kSelectText), "focus main/2");
  EXPECT_EQ(Act(field, ElementAction::kSelectText), "focus main/2");
  EXPECT_EQ(Act(Some("button"), ElementAction::kSelectText),
            "it holds no text that can be edited");
}

TEST_F(PageActionsTest, OpensOnlyWhatIsClosed) {
  EXPECT_EQ(Act(Some("button", {"collapsed"}), ElementAction::kExpand),
            "expand main/2");
  EXPECT_EQ(Act(Some("button", {"expanded"}), ElementAction::kExpand),
            "nothing");
  EXPECT_EQ(Act(Some("button", {"expanded"}), ElementAction::kCollapse),
            "collapse main/2");
  EXPECT_EQ(Act(Some("button", {"collapsed"}), ElementAction::kCollapse),
            "nothing");
  EXPECT_EQ(Act(Some("button"), ElementAction::kExpand),
            "it does not open or close");
}

TEST_F(PageActionsTest, StepsAValue) {
  const Strings steps = {"decrement", "increment"};
  EXPECT_EQ(Act(Some("slider", {}, steps), ElementAction::kIncrement),
            "increment main/2");
  EXPECT_EQ(Act(Some("slider", {}, steps), ElementAction::kDecrement),
            "decrement main/2");
  EXPECT_EQ(Act(Some("button"), ElementAction::kIncrement),
            "its value does not go in steps");
}

TEST_F(PageActionsTest, SaysWhatAnElementCanDo) {
  const auto actions = [this](const Element& element) {
    Load({element});
    return DescribeActions(tree_, tree_.Find("main", 2));
  };
  const std::string mouse =
      R"("scroll-into-view", "hover", "click", "double-click")";
  EXPECT_EQ(actions(Some("paragraph")), mouse);
  EXPECT_EQ(actions(Some("button", {"focusable", "collapsed"})),
            R"("press", "focus", "expand", "collapse", )" + mouse);
  EXPECT_EQ(actions(Some("textField", {"focusable", "editable"})),
            R"("press", "set-value", "focus", "select-text", )" + mouse);
  Element list = Some("comboBoxSelect");
  EXPECT_EQ(actions(list), R"("press", )" + mouse);
  list.inside = {Make(3, "menuListOption", "A")};
  EXPECT_EQ(actions(list), R"("press", "set-value", )" + mouse);
  list.node.restriction = Restriction::kReadOnly;
  EXPECT_EQ(actions(list), R"("press", )" + mouse);
  list.node.restriction = Restriction::kNone;
  list.inside[0].node.restriction = Restriction::kDisabled;
  EXPECT_EQ(actions(list), R"("press", )" + mouse) << "none can be chosen";
  Element disabled = Some("button");
  disabled.node.restriction = Restriction::kDisabled;
  EXPECT_EQ(actions(disabled), "");
}

TEST_F(PageActionsTest, FindsTheListOfAnOption) {
  Load({Make(2, "comboBoxSelect", "",
             {Make(3, "menuListPopup", "",
                   {Make(4, "optGroup", "", {Make(5, "menuListOption")})})}),
        Make(6, "listBox", "", {Make(7, "listBoxOption")}),
        Make(8, "menuListOption")});
  const auto choice_of = [&](int32_t node) {
    return ChoiceOf(tree_, tree_.Find("main", node));
  };
  ASSERT_TRUE(choice_of(5));
  EXPECT_EQ(choice_of(5).node->id, 2);
  EXPECT_FALSE(choice_of(7));
  EXPECT_FALSE(choice_of(8));
}

TEST_F(PageActionsTest, PointsAtTheMiddleOfWhatIsInView) {
  const auto point = [&](const PageRect& bounds) {
    Element element = Some("button");
    element.node.bounds = bounds;
    Load({element});
    const auto at = TargetOn(tree_, tree_.Find("main", 2));
    return at ? std::to_string(at->middle.x) + "," +
                    std::to_string(at->middle.y)
              : "nowhere";
  };
  EXPECT_EQ(point({10, 20, 30, 40}), "25,40");
  EXPECT_EQ(point({-20, 580, 40, 100}), "10,590");
  EXPECT_EQ(point({0.4, 0.4, 0.4, 0.4}), "0,0");
  EXPECT_EQ(point({0, 600, 10, 10}), "nowhere");
  EXPECT_FALSE(TargetOn(tree_, tree_.Find("main", 2)));
  point({-20, 580, 50, 100});
  EXPECT_EQ(TargetOn(tree_, tree_.Find("main", 2))->width, 30);
  EXPECT_EQ(TargetOn(tree_, tree_.Find("main", 2))->height, 20);
}

}  // namespace
}  // namespace t1000
