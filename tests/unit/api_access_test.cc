// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/access.h"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include "temporary_directory.h"

namespace t1000 {
namespace {

int Mode(const std::filesystem::path& path) {
  struct stat status = {};
  EXPECT_EQ(stat(path.c_str(), &status), 0) << path;
  return status.st_mode & 0777;
}

TEST(RuntimeDirectoryTest, FollowsTheVariable) {
  EXPECT_EQ(RuntimeDirectory("/run/me", 7), "/run/me");
  for (const char* unusable : {(const char*)nullptr, "", "relative"}) {
    EXPECT_EQ(RuntimeDirectory(unusable, 7), "/run/user/7");
  }
}

TEST(ApiPlaceTest, IsPrivateAndRemovesTheSocket) {
  const TemporaryDirectory runtime;
  const std::filesystem::path directory = runtime.path() / "t1000";
  std::filesystem::create_directory(directory);
  ASSERT_EQ(chmod(directory.c_str(), 0755), 0);
  std::string error;
  auto place = ApiPlace::Claim(runtime.path(), error);
  ASSERT_TRUE(place) << error;
  EXPECT_EQ(Mode(directory), 0700);
  EXPECT_EQ(place->socket(), directory / "api.sock");
  std::ofstream(place->socket()) << "stands for the socket";
  place.reset();
  EXPECT_FALSE(std::filesystem::exists(directory / "api.sock"));
}

TEST(ApiPlaceTest, OnlyOneCanHaveIt) {
  const TemporaryDirectory runtime;
  std::string error;
  auto first = ApiPlace::Claim(runtime.path(), error);
  ASSERT_TRUE(first) << error;
  std::ofstream(first->socket()) << "stands for the socket";
  EXPECT_FALSE(ApiPlace::Claim(runtime.path(), error));
  EXPECT_NE(error.find("another T1000"), std::string::npos) << error;
  EXPECT_TRUE(std::filesystem::exists(first->socket()));
  first.reset();
  EXPECT_TRUE(ApiPlace::Claim(runtime.path(), error));
}

TEST(ApiPlaceTest, SaysWhichDirectoryDoesNotWork) {
  std::string error;
  EXPECT_FALSE(ApiPlace::Claim("/no/such", error));
  EXPECT_NE(error.find("/no/such/t1000: No such file"), std::string::npos)
      << error;
  EXPECT_NE(error.find("XDG_RUNTIME_DIR"), std::string::npos) << error;
}

}  // namespace
}  // namespace t1000
