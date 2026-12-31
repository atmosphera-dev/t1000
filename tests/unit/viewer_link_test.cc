// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/viewer_link.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "temporary_directory.h"

namespace t1000 {
namespace {

TEST(ViewerLinkTest, PutsTheTokenWhereBrowsersKeepIt) {
  EXPECT_EQ(ViewerLink("ws://127.0.0.1:4000/api", "0f3a"),
            "http://127.0.0.1:4000/#token=0f3a");
  EXPECT_EQ(ViewerLink("ws://[::1]:4000/api", "a+b%20&c=/~"),
            "http://[::1]:4000/#token=a%2Bb%2520%26c%3D%2F~");
}

TEST(FindViewerLinkTest, ReadsWhatT1000Wrote) {
  const TemporaryDirectory runtime;
  const FoundViewerLink none = FindViewerLink(runtime.path());
  EXPECT_EQ(none.link, "");
  EXPECT_NE(none.error.find("t1000 serve --viewer"), std::string::npos);
  EXPECT_NE(none.error.find("api.websocket.enabled"), std::string::npos);

  std::filesystem::create_directory(runtime.path() / "t1000");
  const auto file = runtime.path() / "t1000/api.json";
  std::ofstream(file) << R"({"url": "ws://127.0.0.1:1/api", "token": "t"})";
  const FoundViewerLink found = FindViewerLink(runtime.path());
  EXPECT_EQ(found.link, "http://127.0.0.1:1/#token=t");
  EXPECT_EQ(found.error, "");

  for (const char* wrong : {"", "[]", "{}", R"({"url": 1, "token": "t"})"}) {
    std::ofstream(file) << wrong;
    EXPECT_EQ(FindViewerLink(runtime.path()).link, "") << wrong;
    EXPECT_NE(FindViewerLink(runtime.path()).error, "") << wrong;
  }
}

}  // namespace
}  // namespace t1000
