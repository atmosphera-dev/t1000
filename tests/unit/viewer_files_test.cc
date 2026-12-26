// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/viewer_files.h"

#include <gtest/gtest.h>

namespace t1000 {
namespace {

TEST(ViewerFilesTest, FindsFilesByTheirPath) {
  const ViewerFile* const page = FindViewerFile("/");
  ASSERT_TRUE(page);
  EXPECT_EQ(page->name, "index.html");
  EXPECT_TRUE(page->content.starts_with("<!doctype html>"));
  EXPECT_TRUE(page->content.ends_with("</html>\n"));
  EXPECT_EQ(FindViewerFile("/index.html"), page);
  ASSERT_TRUE(FindViewerFile("/session.js"));
  EXPECT_EQ(FindViewerFile("/session.js")->name, "session.js");
  for (const char* path : {"", "index.html", "//", "/Session.js", "/x.js"}) {
    EXPECT_FALSE(FindViewerFile(path)) << path;
  }
}

TEST(ViewerFilesTest, KeepsEveryByte) {
  const ViewerFile* const list = FindViewerFile("/public_suffix_list.dat");
  ASSERT_TRUE(list);
  // Names in other scripts are in it, and its license.
  EXPECT_NE(list->content.find("\n\u4e2d\u56fd\n"), std::string_view::npos);
  EXPECT_NE(list->content.find("Mozilla Public"), std::string_view::npos);
}

TEST(ContentTypeOfTest, GoesByTheEnding) {
  EXPECT_EQ(ContentTypeOf("a.html"), "text/html; charset=utf-8");
  EXPECT_EQ(ContentTypeOf("a.js"), "text/javascript; charset=utf-8");
  EXPECT_EQ(ContentTypeOf("a.css"), "text/css; charset=utf-8");
  EXPECT_EQ(ContentTypeOf("a.dat"), "text/plain; charset=utf-8");
}

}  // namespace
}  // namespace t1000
