// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "cli/arguments.h"

#include <chrono>

#include <gtest/gtest.h>

namespace t1000 {
namespace {

using std::chrono::seconds;

TEST(ParseArgumentsTest, Version) {
  const ParsedArguments parsed = ParseArguments({"--version"});
  ASSERT_TRUE(parsed.arguments);
  EXPECT_EQ(parsed.arguments->command, Command::kVersion);
}

TEST(ParseArgumentsTest, CheckDefaults) {
  const ParsedArguments parsed = ParseArguments({"check"});
  ASSERT_TRUE(parsed.arguments);
  EXPECT_EQ(parsed.arguments->command, Command::kCheck);
  EXPECT_EQ(parsed.arguments->check.url, "");
  EXPECT_FALSE(parsed.arguments->check.allow_unprotected);
  EXPECT_EQ(parsed.arguments->check.timeout, seconds(60));
  EXPECT_FALSE(parsed.arguments->json);
}

TEST(ParseArgumentsTest, CheckWithEveryOption) {
  const ParsedArguments parsed = ParseArguments(
      {"check", "--url", "http://localhost:8080/", "--allow-unprotected",
       "--json", "--timeout", "5", "--screenshot", "a.png"});
  ASSERT_TRUE(parsed.arguments);
  EXPECT_EQ(parsed.arguments->check.url, "http://localhost:8080/");
  EXPECT_EQ(parsed.arguments->check.screenshot, "a.png");
  EXPECT_TRUE(parsed.arguments->check.allow_unprotected);
  EXPECT_EQ(parsed.arguments->check.timeout, seconds(5));
  EXPECT_TRUE(parsed.arguments->json);
}

TEST(ParseArgumentsTest, Viewer) {
  const ParsedArguments parsed = ParseArguments({"viewer"});
  ASSERT_TRUE(parsed.arguments);
  EXPECT_EQ(parsed.arguments->command, Command::kViewer);
}

TEST(ParseArgumentsTest, Serve) {
  const ParsedArguments parsed = ParseArguments({"serve"});
  ASSERT_TRUE(parsed.arguments);
  EXPECT_EQ(parsed.arguments->command, Command::kServe);
  EXPECT_EQ(parsed.arguments->serve.config, "");
  EXPECT_FALSE(parsed.arguments->serve.viewer);
  const ParsedArguments with_file =
      ParseArguments({"serve", "--config", "my.json"});
  ASSERT_TRUE(with_file.arguments);
  EXPECT_EQ(with_file.arguments->serve.config, "my.json");
  for (const auto& words : std::vector<std::vector<std::string_view>>{
           {"serve", "--viewer", "--config", "my.json"},
           {"serve", "--config", "my.json", "--viewer"}}) {
    const ParsedArguments with_viewer = ParseArguments(words);
    ASSERT_TRUE(with_viewer.arguments);
    EXPECT_TRUE(with_viewer.arguments->serve.viewer);
    EXPECT_EQ(with_viewer.arguments->serve.config, "my.json");
  }
}

TEST(ParseArgumentsTest, RejectsWrongCommandLines) {
  const std::vector<std::vector<std::string_view>> wrong = {
      {},
      {""},
      {"run"},
      {"--json"},
      {"--version", "check"},
      {"check", "http://localhost/"},
      {"check", "--unknown"},
      {"check", "--url"},
      {"check", "--url", ""},
      {"check", "--timeout"},
      {"check", "--timeout", "0"},
      {"check", "--screenshot", "a.png"},
      {"check", "--url", "http://a/", "--screenshot"},
      {"serve", "my.json"},
      {"serve", "--config"},
      {"serve", "--config", ""},
      {"serve", "--json"},
      {"serve", "--viewer", "yes"},
      {"viewer", "--config"},
  };
  for (const auto& words : wrong) {
    const ParsedArguments parsed = ParseArguments(words);
    EXPECT_FALSE(parsed.arguments);
    EXPECT_FALSE(parsed.error.empty());
  }
}

TEST(ParseTimeoutTest, AcceptsWholeSeconds) {
  EXPECT_EQ(ParseTimeout("1"), seconds(1));
  EXPECT_EQ(ParseTimeout("4294967295"), seconds(4294967295));
}

TEST(ParseTimeoutTest, RejectsEverythingElse) {
  for (const char* text :
       {"", "0", "-1", "+1", " 1", "1 ", "1s", "1.5", "4294967296"}) {
    EXPECT_FALSE(ParseTimeout(text)) << text;
  }
}

TEST(UsageTextTest, NamesEveryOption) {
  const std::string usage = UsageText();
  for (const char* option :
       {"--version", "check", "--url", "serve", "--config", "--viewer",
        "--allow-unprotected", "--json", "--timeout", "--screenshot"}) {
    EXPECT_NE(usage.find(option), std::string::npos) << option;
  }
}

}  // namespace
}  // namespace t1000
