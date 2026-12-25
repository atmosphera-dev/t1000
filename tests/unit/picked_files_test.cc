// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "files/picked_files.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "print_files.h"

namespace t1000 {
namespace {

UploadFile File(const std::string& name, const std::string& content = "") {
  return {name, "text/plain", content};
}

std::optional<PickerError> ErrorFor(PickerKind kind,
                                    const std::vector<UploadFile>& files) {
  return MakePickedFiles(kind, files).error;
}

// "name(child child)" for a folder.
std::string Outline(const PickedFile& file) {
  std::string text = file.name;
  if (file.is_folder) {
    text += "(";
    for (const auto& child : file.children) {
      text += (text.back() == '(' ? "" : " ") + Outline(*child);
    }
    text += ")";
  }
  return text;
}

TEST(PickedFilesTest, KeepsNamesTypesAndContents) {
  const auto result = MakePickedFiles(
      PickerKind::kFiles, {File("a.txt", "one"), File("a.txt", "two")});
  EXPECT_FALSE(result.error);
  ASSERT_EQ(result.files.size(), 2u);
  EXPECT_EQ(result.files[0]->name, "a.txt");
  EXPECT_EQ(result.files[0]->type, "text/plain");
  EXPECT_EQ(result.files[0]->content, "one");
  EXPECT_FALSE(result.files[0]->is_folder);
  EXPECT_EQ(result.files[1]->content, "two");
}

TEST(PickedFilesTest, RefusesTheWrongNumberOfFiles) {
  for (const auto kind :
       {PickerKind::kFile, PickerKind::kFiles, PickerKind::kFolder}) {
    EXPECT_EQ(ErrorFor(kind, {}), PickerError::kNoFiles);
  }
  EXPECT_EQ(ErrorFor(PickerKind::kFile, {File("a"), File("b")}),
            PickerError::kTooManyFiles);
  EXPECT_FALSE(ErrorFor(PickerKind::kFile, {File("a")}));
}

TEST(PickedFilesTest, RefusesNamesThatAreNotOne) {
  const std::vector<std::string> bad = {"",
                                        ".",
                                        "..",
                                        "a/b",
                                        "a\\b",
                                        std::string("a\0b", 3),
                                        "\xff",
                                        "a\xc3",         // Cut off.
                                        "\xc0\xaf",      // Longer than needed.
                                        "\xe0\x80\xaf",  // The same.
                                        "\xf0\x80\x80\xaf",
                                        "\xed\xa0\x80",  // Half a pair.
                                        "\xf4\x90\x80\x80"};
  for (const std::string& name : bad) {
    EXPECT_EQ(ErrorFor(PickerKind::kFile, {File(name)}), PickerError::kBadName)
        << testing::PrintToString(name);
  }
  for (const std::string name :
       {"a b", "...", ".hidden", "\u00e9\u20ac\U0001F600.txt", "\u05e9"}) {
    EXPECT_FALSE(ErrorFor(PickerKind::kFile, {File(name)})) << name;
  }
}

TEST(PickedFilesTest, RefusesATypeThatIsNoText) {
  EXPECT_EQ(ErrorFor(PickerKind::kFile, {{"a", "\xff", ""}}),
            PickerError::kBadName);
  EXPECT_FALSE(ErrorFor(PickerKind::kFile, {{"a", "", ""}}));
}

TEST(PickedFilesTest, BuildsAFolder) {
  const auto result = MakePickedFiles(
      PickerKind::kFolder, {File("top/z.txt", "z"), File("top/sub/deep/a.txt"),
                            File("top/sub/b.txt", "b")});
  EXPECT_FALSE(result.error);
  ASSERT_EQ(result.files.size(), 1u);
  EXPECT_EQ(Outline(*result.files[0]), "top(sub(deep(a.txt) b.txt) z.txt)");
  EXPECT_EQ(result.files[0]->children[1]->content, "z");
}

TEST(PickedFilesTest, RefusesFoldersThatAreTooDeep) {
  std::string path = "a";
  for (size_t depth = 0; depth < kMaxFolderDepth; ++depth) {
    path = "f/" + path;
  }
  EXPECT_FALSE(ErrorFor(PickerKind::kFolder, {File(path)}));
  EXPECT_EQ(ErrorFor(PickerKind::kFolder, {File("f/" + path)}),
            PickerError::kTooDeep);
}

TEST(PickedFilesTest, RefusesFoldersThatDoNotFit) {
  const auto error = [](const std::vector<UploadFile>& files) {
    return ErrorFor(PickerKind::kFolder, files);
  };
  EXPECT_EQ(error({File("a.txt")}), PickerError::kBadName);
  EXPECT_EQ(error({File("/a.txt")}), PickerError::kBadName);
  EXPECT_EQ(error({File("top/")}), PickerError::kBadName);
  EXPECT_EQ(error({File("top//a.txt")}), PickerError::kBadName);
  EXPECT_EQ(error({File("top/../a.txt")}), PickerError::kBadName);
  EXPECT_EQ(error({File("one/a"), File("two/a")}),
            PickerError::kSeveralFolders);
  EXPECT_EQ(error({File("top/a"), File("top/a")}), PickerError::kSameName);
  EXPECT_EQ(error({File("top/a"), File("top/a/b")}), PickerError::kSameName);
  EXPECT_EQ(error({File("top/a/b"), File("top/a")}), PickerError::kSameName);
}

}  // namespace
}  // namespace t1000
