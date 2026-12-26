// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/page_loads.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>

namespace t1000 {
namespace {

using Kind = PageLoads::Kind;

class PageLoadsTest : public testing::Test {
 protected:
  void Start(const std::string& load, const std::string& type) {
    EXPECT_FALSE(loads_.Hear("Page.frameStartedNavigating",
                             {{"loaderId", load}, {"navigationType", type}}));
  }
  std::optional<Kind> Arrive(const std::string& load) {
    return loads_.Hear(
        "Page.frameNavigated",
        {{"type", "Navigation"}, {"frame", {{"loaderId", load}}}});
  }

  PageLoads loads_;
};

TEST_F(PageLoadsTest, KnowsHowAPageCame) {
  const auto kind_of = [this](const std::string& type) {
    Start("L", type);
    return Arrive("L");
  };
  EXPECT_EQ(kind_of("differentDocument"), Kind::kNew);
  EXPECT_EQ(kind_of("reload"), Kind::kReload);
  EXPECT_EQ(kind_of("reloadBypassingCache"), Kind::kReload);
  EXPECT_EQ(kind_of("historyDifferentDocument"), Kind::kHistory);
  EXPECT_EQ(kind_of("restore"), Kind::kHistory);
  EXPECT_EQ(kind_of("something new"), Kind::kUnknown);
  EXPECT_EQ(Arrive("L"), Kind::kUnknown) << "that one is over";
}

TEST_F(PageLoadsTest, KnowsAPageThatTheBrowserHadKept) {
  EXPECT_EQ(
      loads_.Hear("Page.frameNavigated", {{"type", "BackForwardCacheRestore"},
                                          {"frame", {{"loaderId", "L"}}}}),
      Kind::kHistory);
}

TEST_F(PageLoadsTest, TellsFramesAndOtherLoadsApart) {
  Start("page", "reload");
  Start("frame", "differentDocument");
  EXPECT_FALSE(
      loads_.Hear("Page.frameNavigated",
                  {{"frame", {{"loaderId", "frame"}, {"parentId", "F"}}}}));
  EXPECT_EQ(Arrive("page"), Kind::kReload);
  EXPECT_FALSE(loads_.Hear("Page.frameNavigated", Json::object()));
  EXPECT_FALSE(loads_.Hear("Page.loadEventFired", Json::object()));
}

TEST_F(PageLoadsTest, ForgetsTheOldest) {
  for (size_t i = 0; i <= PageLoads::kMostOpen; ++i) {
    Start(std::to_string(i), "differentDocument");
  }
  EXPECT_EQ(Arrive("0"), Kind::kUnknown);
  EXPECT_EQ(Arrive("1"), Kind::kNew);
}

}  // namespace
}  // namespace t1000
