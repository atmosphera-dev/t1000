// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/bounds.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>

#include "page_builder.h"

namespace t1000 {
namespace {

Element At(PageRect bounds, Element element) {
  element.node.bounds = bounds;
  return element;
}

std::string Text(const std::optional<PageRect>& rect) {
  if (!rect) {
    return "nothing";
  }
  std::string text;
  for (const double side : {rect->x, rect->y, rect->width, rect->height}) {
    text += std::to_string(static_cast<int>(side)) + " ";
  }
  return text;
}

TEST(PageBoundsTest, OverlapIsWhatBothHave) {
  EXPECT_EQ(Text(Overlap({0, 0, 10, 10}, {5, 6, 10, 10})), "5 6 5 4 ");
  EXPECT_EQ(Text(Overlap({0, 0, 10, 10}, {10, 0, 5, 5})), "nothing");
  EXPECT_EQ(Text(Overlap({0, 0, 10, 10}, {2, 2, 0, 5})), "nothing");
}

TEST(PageBoundsTest, TellsWhatOfAnElementIsInView) {
  PageTree tree;
  Element host = At({50, 50, 100, 100}, Make(4, "iframe"));
  host.node.child_frame = "inner";
  const auto main = MakeFrame(
      "main",
      At({0, 0, 200, 100},
         Make(1, "rootWebArea", "",
              {At({10, 10, 20, 20}, Make(2, "button")),
               At({190, 90, 20, 20}, Make(3, "button")), host,
               At({0, 500, 20, 20}, Make(5, "button")), Make(6, "button")})));
  const auto inner = MakeFrame(
      "inner",
      At({50, 50, 100, 100}, Make(1, "rootWebArea", "",
                                  {At({40, 60, 50, 50}, Make(2, "button")),
                                   At({60, 110, 20, 20}, Make(3, "button"))})),
      "main");
  const auto loose =
      MakeFrame("loose", At({0, 0, 50, 50}, Make(1, "rootWebArea")), "main");
  ASSERT_EQ(tree.Apply(WholePage(1, {main, inner, loose})),
            PageTree::Outcome::kApplied);
  const auto in_view = [&](const std::string& frame, int32_t node) {
    return Text(PartInView(tree, tree.Find(frame, node)));
  };
  EXPECT_EQ(in_view("main", 2), "10 10 20 20 ");
  EXPECT_EQ(in_view("main", 3), "190 90 10 10 ");
  EXPECT_EQ(in_view("main", 5), "nothing") << "further down";
  EXPECT_EQ(in_view("main", 6), "nothing") << "the engine cannot tell";
  EXPECT_EQ(in_view("inner", 2), "50 60 40 40 ") << "cut by frame and view";
  EXPECT_EQ(in_view("inner", 3), "nothing") << "in its frame, below the view";
  EXPECT_EQ(in_view("loose", 1), "nothing") << "nothing shows this frame";
}

}  // namespace
}  // namespace t1000
