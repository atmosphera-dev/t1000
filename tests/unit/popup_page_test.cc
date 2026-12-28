// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/popup_page.h"

#include <gtest/gtest.h>

namespace t1000 {
namespace {

TEST(PopupPageTest, ComesAfterTheEmptyDocument) {
  PopupPage page;
  EXPECT_FALSE(page.TitleChanged(2, ""));
  EXPECT_FALSE(page.Loaded(2, 0));
  EXPECT_TRUE(page.TitleChanged(3, "Title"));
  EXPECT_TRUE(page.Loaded(3, 0)) << "it stays";
}

TEST(PopupPageTest, MayBeBlank) {
  PopupPage page;
  EXPECT_FALSE(page.TitleChanged(2, ""));
  EXPECT_FALSE(page.Loaded(2, 0));
  EXPECT_TRUE(page.TitleChanged(3, "about:blank"));
  PopupPage late;
  EXPECT_TRUE(late.TitleChanged(3, "about:blank"));
}

TEST(PopupPageTest, MayHaveNoTitle) {
  PopupPage page;
  EXPECT_FALSE(page.Loaded(2, 0));
  EXPECT_TRUE(page.TitleChanged(3, ""));
}

TEST(PopupPageTest, MayBeThereAlready) {
  PopupPage titled;
  EXPECT_TRUE(titled.TitleChanged(3, "Title"));
  PopupPage untitled;
  EXPECT_FALSE(untitled.TitleChanged(3, ""));
  EXPECT_TRUE(untitled.Loaded(3, 200));
}

TEST(PopupPageTest, MayFailToLoad) {
  PopupPage page;
  EXPECT_TRUE(page.Loaded(2, -102));
}

}  // namespace
}  // namespace t1000
