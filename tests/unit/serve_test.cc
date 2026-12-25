// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "serve/serve.h"

#include <gtest/gtest.h>

#include "cli/exit_codes.h"

namespace t1000 {
namespace {

TEST(ServeTest, NeedsTheRightAlloyBeforeAnythingElse) {
  ServeOptions options;
  options.config = "/no/such/file";
  EXPECT_EQ(Serve(options, MakeAbiStatus("other", "expected")),
            kExitWrongAlloyBuild);
  EXPECT_EQ(Serve(options, MakeAbiStatus("same", "same")),
            kExitWrongConfiguration);
}

TEST(ChooseConfigFileTest, OnlyTheUsualFileMayBeMissing) {
  EXPECT_EQ(ChooseConfigFile("/no/such/file", "/dev/null"), "/no/such/file");
  EXPECT_EQ(ChooseConfigFile("", "/dev/null"), "/dev/null");
  EXPECT_EQ(ChooseConfigFile("", "/no/such/file"), std::nullopt);
  EXPECT_EQ(ChooseConfigFile("", std::nullopt), std::nullopt);
}

TEST(ReadyLineTest, SaysWhatIsRunning) {
  EXPECT_EQ(ReadyLine("/a/config.json", 2),
            "t1000 is ready (plugins: 2, configuration: /a/config.json)");
  EXPECT_EQ(ReadyLine(std::nullopt, 0),
            "t1000 is ready (plugins: 0, configuration: none)");
  EXPECT_EQ(ReadyLine("/a\nb\r.json", 0),
            "t1000 is ready (plugins: 0, configuration: /a\\nb\\r.json)");
}

}  // namespace
}  // namespace t1000
