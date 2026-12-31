// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/options.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

#include "page_builder.h"

namespace t1000 {
namespace {

class PageOptionsTest : public testing::Test {
 protected:
  // An element with ID 2 and these inside.
  NodePlace Load(const std::string& role,
                 std::vector<Element> inside,
                 std::vector<std::string> states = {}) {
    Element list = Make(2, role, "List", std::move(inside));
    list.node.states = std::move(states);
    Element root = Make(1, "rootWebArea", "", {std::move(list)});
    EXPECT_EQ(tree_.Apply(WholePage(++sequence_, {MakeFrame("main", root)})),
              PageTree::Outcome::kApplied);
    return tree_.Find("main", 2);
  }

  std::vector<int32_t> Options(const NodePlace& list) {
    std::vector<int32_t> ids;
    for (const NodePlace& option : OptionsOf(tree_, list)) {
      ids.push_back(option.node->id);
    }
    return ids;
  }

  uint64_t sequence_ = 0;
  PageTree tree_;
};

TEST_F(PageOptionsTest, KnowsWhatIsAChoice) {
  EXPECT_TRUE(IsChoice(Load("comboBoxSelect", {})));
  EXPECT_TRUE(IsChoice(Load("comboBoxMenuButton", {})));
  EXPECT_TRUE(IsChoice(Load("listBox", {})));
  EXPECT_FALSE(IsChoice(Load("comboBoxGrouping", {}, {"editable"})));
  EXPECT_FALSE(IsChoice(Load("textFieldWithComboBox", {}, {"editable"})));
  EXPECT_FALSE(IsChoice(Load("button", {})));
}

TEST_F(PageOptionsTest, FindsThemInGroupsInTheirOrder) {
  Element hidden = Make(9, "menuListOption", "Hidden");
  hidden.node.ignored = true;
  EXPECT_EQ(Options(Load("comboBoxSelect",
                         {Make(3, "menuListPopup", "",
                               {Make(4, "menuListOption", "A"),
                                Make(5, "group", "",
                                     {Make(6, "menuListOption", "B"),
                                      Make(7, "menuListOption")}),
                                Make(8, "menuListOption", "C"), hidden})})),
            (std::vector<int32_t>{4, 6, 7, 8}));
}

TEST_F(PageOptionsTest, TakesTheOneThatCanBeChosen) {
  Element off = Make(3, "listBoxOption", "Same");
  off.node.restriction = Restriction::kDisabled;
  Element alone = Make(5, "listBoxOption", "Off");
  alone.node.restriction = Restriction::kDisabled;
  const NodePlace list =
      Load("listBox", {off, Make(4, "listBoxOption", " Same  one"),
                       Make(6, "listBoxOption", "Same"), alone});
  const auto options = OptionsOf(tree_, list);
  EXPECT_EQ(OptionThatReads(options, "Same").node->id, 6);
  EXPECT_EQ(OptionThatReads(options, "Same one ").node->id, 4);
  EXPECT_EQ(OptionThatReads(options, "Off").node->id, 5);
  EXPECT_FALSE(OptionThatReads(options, "same"));
}

TEST_F(PageOptionsTest, TellsTheFirstTwenty) {
  std::vector<Element> many;
  for (int i = 0; i < 21; ++i) {
    many.push_back(Make(10 + i, "listBoxOption", "N" + std::to_string(i)));
  }
  many[0].node.name = std::string(101, 'x');
  const std::string told =
      DescribeOptions(OptionsOf(tree_, Load("listBox", many)), "Z");
  EXPECT_TRUE(
      told.starts_with("There is no option \"Z\" in it. The first 20 "
                       "of 21 are: \"" +
                       std::string(100, 'x') + "...\", \"N1\", "))
      << told;
  EXPECT_TRUE(told.ends_with(", \"N19\".")) << told;
  EXPECT_NE(DescribeOptions({}, "Z").find("opened first"), std::string::npos);
}

}  // namespace
}  // namespace t1000
