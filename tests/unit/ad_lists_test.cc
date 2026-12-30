// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/ad_lists.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

namespace t1000 {
namespace {

namespace fs = std::filesystem;

class AdListsTest : public testing::Test {
 protected:
  void SetUp() override { fs::create_directories(own_); }
  void TearDown() override { fs::remove_all(home_); }

  static void MakeLists(const fs::path& directory) {
    fs::create_directories(directory / "lists/catalog");
    std::ofstream(directory / "lists/catalog/list_catalog.json") << "[]";
  }

  const fs::path home_ =
      testing::TempDir() + "ad_lists_test_" + std::to_string(getpid());
  const fs::path own_ = home_ / "program";
};

TEST_F(AdListsTest, AreTheOwnOnesOrTheConfiguredOnes) {
  const AdLists none = FindAdLists({}, own_);
  EXPECT_EQ(none.directory, "");
  EXPECT_EQ(none.error, "");
  EXPECT_EQ(DescribeAdLists(none), "no ad blocking: no filter lists");
  MakeLists(own_ / "lists");
  const AdLists beside = FindAdLists({}, own_);
  EXPECT_EQ(beside.directory, own_ / "lists");
  EXPECT_EQ(beside.error, "");
  MakeLists(home_ / "mine");
  const AdLists mine = FindAdLists({.lists = home_ / "mine"}, own_);
  EXPECT_EQ(mine.directory, home_ / "mine");
  EXPECT_EQ(DescribeAdLists(mine), "ad blocking with the filter lists in " +
                                       (home_ / "mine").string());
}

TEST_F(AdListsTest, CanBeTurnedOff) {
  MakeLists(own_ / "lists");
  // Then it does not matter whether the others are there.
  for (const AdListsConfig& config :
       {AdListsConfig{.enabled = false},
        AdListsConfig{.enabled = false, .lists = home_ / "missing"}}) {
    const AdLists off = FindAdLists(config, own_);
    EXPECT_EQ(off.directory, "");
    EXPECT_EQ(off.error, "");
    EXPECT_EQ(DescribeAdLists(off), "no ad blocking: adblock.enabled is false");
  }
}

TEST_F(AdListsTest, SaysWhyNoSessionCouldStartWithThem) {
  const auto problem = [this](const fs::path& configured) {
    const std::string error = FindAdLists({.lists = configured}, own_).error;
    const std::string start = "adblock.lists: " + configured.string() + " ";
    EXPECT_TRUE(error.starts_with(start)) << error;
    return error.substr(std::min(start.size(), error.size()));
  };
  EXPECT_EQ(problem("mine"), "is not an absolute path");
  EXPECT_EQ(problem(home_ / "missing"), "is not a directory");
  std::ofstream(home_ / "file") << "text";
  EXPECT_EQ(problem(home_ / "file"), "is not a directory");
  fs::create_directories(home_ / "empty");
  EXPECT_EQ(problem(home_ / "empty"), "has no lists/catalog/list_catalog.json");
  // A directory in its place is no catalog either.
  fs::create_directories(home_ / "odd/lists/catalog/list_catalog.json");
  EXPECT_EQ(problem(home_ / "odd"), "has no lists/catalog/list_catalog.json");
  MakeLists(home_ / "closed");
  fs::permissions(home_ / "closed", fs::perms::none);
  if (geteuid() != 0) {  // Nothing is closed to root.
    EXPECT_EQ(problem(home_ / "closed"), "cannot be read");
  }
  fs::permissions(home_ / "closed", fs::perms::owner_all);
}

}  // namespace
}  // namespace t1000
