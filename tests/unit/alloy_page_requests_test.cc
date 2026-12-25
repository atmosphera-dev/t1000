// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/alloy_page_requests.h"

#include <gtest/gtest.h>

#include "print_files.h"

namespace t1000 {
namespace {

TEST(AlloyPageRequestsTest, KnowsThePickersItCanAnswer) {
  EXPECT_EQ(PickerKindFor("upload"), PickerKind::kFile);
  EXPECT_EQ(PickerKindFor("open"), PickerKind::kFile);
  EXPECT_EQ(PickerKindFor("upload-multiple"), PickerKind::kFiles);
  EXPECT_EQ(PickerKindFor("open-multiple"), PickerKind::kFiles);
  EXPECT_EQ(PickerKindFor("upload-directory"), PickerKind::kFolder);
  EXPECT_EQ(PickerKindFor("directory"), PickerKind::kFolder);
  for (const char* mode :
       {"save", "download", "clipboard-files", "drop-files", ""}) {
    EXPECT_FALSE(PickerKindFor(mode)) << mode;
  }
}

TEST(AlloyPageRequestsTest, TellsTheTypeFromTheName) {
  EXPECT_EQ(TypeForName("report.pdf"), "application/pdf");
  EXPECT_EQ(TypeForName("a.b.html"), "text/html");
  EXPECT_EQ(TypeForName("noextension"), "application/octet-stream");
  EXPECT_EQ(TypeForName("what.is-this"), "application/octet-stream");
  EXPECT_EQ(TypeForName("dot."), "application/octet-stream");
}

TEST(AlloyPageRequestsTest, AddsSizesWithoutOverflow) {
  EXPECT_EQ(AddSizes(2, 3), 5u);
  EXPECT_EQ(AddSizes(~uint64_t{0}, 0), ~uint64_t{0});
  EXPECT_EQ(AddSizes(~uint64_t{0}, 2), ~uint64_t{0});
}

TEST(AlloyPageRequestsTest, WritesAVersionAsASequence) {
  EXPECT_EQ(ClipboardSequence(1), "00000000000000000000000000000001");
  EXPECT_EQ(ClipboardSequence(~uint64_t{0}),
            "00000000000018446744073709551615");
}

}  // namespace
}  // namespace t1000
