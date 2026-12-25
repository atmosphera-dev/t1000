// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/stream_start.h"

#include <gtest/gtest.h>

namespace t1000 {
namespace {

TEST(StreamStartTest, AnOrdinaryViewStartsAtOnceAndOnlyOnce) {
  StreamStart start(StreamStart::View::kOrdinary);
  EXPECT_TRUE(start.Created());
  EXPECT_FALSE(start.TitleChanged(1, "Title"));
  EXPECT_FALSE(start.Loaded(1, 200));
}

TEST(StreamStartTest, APopupWaitsForThePageAfterTheEmptyDocument) {
  StreamStart start(StreamStart::View::kPopup);
  EXPECT_FALSE(start.Created());
  EXPECT_FALSE(start.TitleChanged(2, ""));
  EXPECT_FALSE(start.Loaded(2, 0));
  EXPECT_TRUE(start.TitleChanged(3, "Title"));
  EXPECT_FALSE(start.Loaded(3, 200));
}

TEST(StreamStartTest, ABlankPageCountsToo) {
  StreamStart start(StreamStart::View::kPopup);
  EXPECT_FALSE(start.Created());
  EXPECT_FALSE(start.TitleChanged(2, ""));
  EXPECT_FALSE(start.Loaded(2, 0));
  EXPECT_TRUE(start.TitleChanged(3, "about:blank"));
  StreamStart late(StreamStart::View::kPopup);
  EXPECT_FALSE(late.Created());
  EXPECT_TRUE(late.TitleChanged(3, "about:blank"));
}

TEST(StreamStartTest, APageWithoutATitleCountsToo) {
  StreamStart start(StreamStart::View::kPopup);
  EXPECT_FALSE(start.Created());
  EXPECT_FALSE(start.Loaded(2, 0));
  EXPECT_TRUE(start.TitleChanged(3, ""));
}

TEST(StreamStartTest, APageThatIsThereAlreadyCountsOnceItSaysSomething) {
  StreamStart titled(StreamStart::View::kPopup);
  EXPECT_FALSE(titled.Created());
  EXPECT_TRUE(titled.TitleChanged(3, "Title"));
  StreamStart untitled(StreamStart::View::kPopup);
  EXPECT_FALSE(untitled.Created());
  EXPECT_FALSE(untitled.TitleChanged(3, ""));
  EXPECT_TRUE(untitled.Loaded(3, 200));
}

TEST(StreamStartTest, APageThatDoesNotLoadCountsToo) {
  StreamStart start(StreamStart::View::kPopup);
  EXPECT_FALSE(start.Created());
  EXPECT_TRUE(start.Loaded(2, -102));
}

}  // namespace
}  // namespace t1000
