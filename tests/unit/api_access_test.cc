// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/access.h"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "commands/json.h"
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

TEST(ApiPlaceTest, RemovesWhatAKilledOneLeft) {
  const TemporaryDirectory runtime;
  std::filesystem::create_directory(runtime.path() / "t1000");
  std::ofstream(runtime.path() / "t1000/api.sock") << "left";
  std::ofstream(runtime.path() / "t1000/api.json") << "left";
  std::string error;
  const auto place = ApiPlace::Claim(runtime.path(), error);
  ASSERT_TRUE(place) << error;
  EXPECT_FALSE(std::filesystem::exists(place->socket()));
  EXPECT_FALSE(std::filesystem::exists(place->access_file()));
}

TEST(ApiPlaceTest, SaysWhichDirectoryDoesNotWork) {
  std::string error;
  EXPECT_FALSE(ApiPlace::Claim("/no/such", error));
  EXPECT_NE(error.find("/no/such/t1000: No such file"), std::string::npos)
      << error;
  EXPECT_NE(error.find("XDG_RUNTIME_DIR"), std::string::npos) << error;
}

TEST(ApiPlaceTest, PublishesTheAddressForTheUserOnly) {
  const TemporaryDirectory runtime;
  std::string error;
  auto place = ApiPlace::Claim(runtime.path(), error);
  ASSERT_TRUE(place) << error;
  std::ofstream(place->access_file()) << "left by a killed one";
  std::ofstream(runtime.path() / "t1000/api.json.new") << "unfinished";
  EXPECT_EQ(place->Publish("ws://a", "secret"), std::nullopt);
  EXPECT_EQ(Mode(place->access_file()), 0600);
  std::ostringstream text;
  text << std::ifstream(place->access_file()).rdbuf();
  EXPECT_EQ(ParseJson(text.str()),
            Json({{"url", "ws://a"}, {"token", "secret"}}));
  const std::filesystem::path file = place->access_file();
  place.reset();
  EXPECT_FALSE(std::filesystem::exists(file));
}

TEST(NewApiTokenTest, IsLongAndNew) {
  const std::string token = NewApiToken();
  EXPECT_EQ(token.size(), 64u);
  EXPECT_EQ(token.find_first_not_of("0123456789abcdef"), std::string::npos);
  EXPECT_NE(token, NewApiToken());
}

TEST(ReadApiTokenTest, TakesOneLineThatFitsIntoAHeader) {
  const TemporaryDirectory directory;
  const std::filesystem::path file = directory.path() / "token";
  std::string error;
  std::ofstream(file) << "s3cret!\n";
  EXPECT_EQ(ReadApiToken(file, error), "s3cret!");
  EXPECT_EQ(error, "");
  for (const char* wrong : {"", "\n", "two words", "two\nlines", "caf\u00e9"}) {
    std::ofstream(file) << wrong;
    error = "";
    EXPECT_EQ(ReadApiToken(file, error), "");
    EXPECT_NE(error.find(file.string()), std::string::npos) << wrong;
  }
  error = "";
  EXPECT_EQ(ReadApiToken(directory.path() / "missing", error), "");
  EXPECT_NE(error, "");
}

TEST(IsSameSecretTest, ComparesAll) {
  EXPECT_TRUE(IsSameSecret("abc", "abc"));
  for (const char* wrong : {"", "ab", "abcd", "xbc", "abx"}) {
    EXPECT_FALSE(IsSameSecret(wrong, "abc")) << wrong;
  }
}

TEST(WebAccessTest, KnowsTheNamesOfItsMachine) {
  WebSocketOptions options;
  options.listen = "box.lan";
  options.hosts = {"Other.LAN", "fd00::1"};
  const WebAccess access(options, "secret");
  for (const char* host :
       {"localhost", "LOCALHOST:80", "127.0.0.1:4000", "[::1]", "[::1]:4000",
        "box.lan:1", "other.lan", "[fd00::1]:80"}) {
    EXPECT_TRUE(access.AllowsHost(host)) << host;
  }
  for (const char* host : {"", ":80", "evil.example", "localhost.evil.example",
                           "[::2]:80", "[", "127.0.0.2"}) {
    EXPECT_FALSE(access.AllowsHost(host)) << host;
  }
}

TEST(WebAccessTest, AllowsItsOwnPagesAndThoseListed) {
  WebSocketOptions options;
  options.origins = {"https://Viewer.example:443", "http://tool.example:8080"};
  const WebAccess access(options, "secret");
  const std::string host = "localhost:4000";
  for (const char* origin :
       {"http://localhost:4000", "https://viewer.example",
        "https://viewer.example:443", "http://tool.example:8080"}) {
    EXPECT_TRUE(access.AllowsOrigin(origin, host)) << origin;
  }
  for (const char* origin :
       {"", "null", "http://localhost", "http://localhost:4001",
        "https://localhost:4000", "http://viewer.example",
        "https://viewer.example.evil.example", "http://tool.example"}) {
    EXPECT_FALSE(access.AllowsOrigin(origin, host)) << origin;
  }
  EXPECT_TRUE(access.AllowsOrigin("http://localhost", "localhost:80"));
}

TEST(WebAccessTest, WantsTheToken) {
  const WebAccess access({}, "secret");
  EXPECT_TRUE(access.HasToken("Bearer secret"));
  EXPECT_TRUE(access.HasToken("bearer secret"));
  for (const char* wrong :
       {"", "secret", "Bearer", "Bearer ", "Bearer secret2", "Basic secret"}) {
    EXPECT_FALSE(access.HasToken(wrong)) << wrong;
  }
}

}  // namespace
}  // namespace t1000
