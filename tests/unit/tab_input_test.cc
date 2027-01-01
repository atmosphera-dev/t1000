// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/tab_input.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "print_input.h"

namespace t1000 {
namespace {

using Texts = std::vector<std::string>;

Texts Made(const TabInput& input) {
  const auto made = MakeMotions(input);
  if (const auto* const failed = std::get_if<InputResult>(&made)) {
    EXPECT_EQ(failed->error, InputError::kBadInput);
    EXPECT_NE(failed->detail, "");
    return {"bad"};
  }
  return Describe(std::get<Motions>(made));
}

TEST(TabInputTest, HoldsKeysAroundAClick) {
  ClickAt click;
  click.point = {1, 2};
  click.held = "Control+Shift";
  EXPECT_EQ(Made(click), (Texts{"key down 17", "key down 16", "go to 1,2",
                                "rest", "down left x1", "rest", "up left x1",
                                "key up 16", "key up 17"}));
}

TEST(TabInputTest, RefusesAClickThatIsNone) {
  ClickAt click;
  for (const int count : {0, -1, 4}) {
    click.count = count;
    EXPECT_EQ(Made(click), Texts{"bad"});
  }
  click.count = 1;
  for (const std::string held : {"a", "Control+a", "Contrl"}) {
    click.held = held;
    EXPECT_EQ(Made(click), Texts{"bad"}) << held;
  }
}

TEST(TabInputTest, MakesTheOtherGestures) {
  EXPECT_EQ(Made(PointAt{{1, 2}}), Texts{"move 1,2"});
  EXPECT_EQ(Made(DragFromTo{{0, 0}, {10, 0}}).size(), 6u);
  EXPECT_EQ(
      Made(TurnWheel{{1, 2}, 0, 100, "Shift"}),
      (Texts{"key down 16", "go to 1,2", "wheel 1,2 by 0,100", "key up 16"}));
  TurnWheel far{{1, 2}, 0, -2000, "", true};
  EXPECT_EQ(Made(far), (Texts{"move 1,2", "wheel 1,2 by 0,-2000"}));
  far.most_down = 800;
  EXPECT_EQ(Made(far), (Texts{"move 1,2", "wheel 1,2 by 0,-666",
                              "wheel 1,2 by 0,-667", "wheel 1,2 by 0,-667"}));
  far.right = 1000;
  far.most_right = 250;
  EXPECT_EQ(Made(far).size(), 5u);
  EXPECT_EQ(Made(far).back(), "wheel 1,2 by 250,-500");
  EXPECT_EQ(Made(MoveAlong{{{1, 2}, {3, 4}}, "Shift"}),
            (Texts{"key down 16", "go to 1,2", "go to 3,4", "key up 16"}));
  EXPECT_EQ(Made(TurnWheel{{1, 2}, 0, 100, "", true}),
            (Texts{"move 1,2", "wheel 1,2 by 0,100"}));
  EXPECT_EQ(Made(HoldButton{{1, 2}, MouseButton::kMiddle, true}),
            (Texts{"move 1,2", "down 1,2 middle x1"}));
  EXPECT_EQ(Made(HoldButton{{1, 2}, MouseButton::kMiddle, false}),
            (Texts{"move 1,2", "up 1,2 middle x1"}));
  EXPECT_EQ(Made(HoldButton{{1, 2}, MouseButton::kLeft, true, 2}),
            (Texts{"move 1,2", "down 1,2 left x2"}));
}

TEST(TabInputTest, PassesAStrokeOfAKeyOn) {
  KeyEvent event;
  event.key.windows_code = 65;
  event.key.character = 'a';
  EXPECT_EQ(Made(event), Texts{"key down 65"});
  event.types = true;
  EXPECT_EQ(Made(event), (Texts{"key down 65", "char 97"}));
  event.down = false;
  EXPECT_EQ(Made(event), Texts{"key up 65"});
}

TEST(TabInputTest, TakesKeysItKnows) {
  EXPECT_EQ(Made(PressKeys{"Tab"}), (Texts{"key down 9", "key up 9"}));
  EXPECT_EQ(Made(PressKeys{"Tabulator"}), Texts{"bad"});
}

TEST(TabInputTest, TakesTextInAnyScript) {
  EXPECT_EQ(Made(TypeText{"\u05e9 \U0001F600\n"}),
            Texts{"text \u05e9 \U0001F600\n"});
  EXPECT_EQ(Made(TypeText{""}), Texts{"bad"});
  EXPECT_EQ(Made(TypeText{"\xff"}), Texts{"bad"});
  EXPECT_EQ(Made(TypeText{std::string(kMaxInputText + 1, 'a')}), Texts{"bad"});
  EXPECT_NE(Made(TypeText{std::string(kMaxInputText, 'a')}), Texts{"bad"});
}

}  // namespace
}  // namespace t1000
