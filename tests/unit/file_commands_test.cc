// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/file_commands.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "commands/base64.h"
#include "session_command_test.h"

namespace t1000 {
namespace {

class FileCommandsTest : public SessionCommandTest {
 protected:
  void SetUp() override { OpenTab(); }

  Json In(Json more = Json::object()) const {
    more["session"] = session_;
    return more;
  }

  std::shared_ptr<PageRequests> Page() {
    return engine->sessions.at(0)->requests();
  }

  void Download(const std::string& name, const std::string& content) {
    EXPECT_TRUE(Page()->OnDownload(1, name, {name, "text/plain", "http://a/"}));
    EXPECT_TRUE(Page()->OnDownloadBytes(name, 0, content));
    EXPECT_TRUE(Page()->OnDownloadComplete(name));
    Run();
  }

  // The page asks for files; |answer_| gets what it is given.
  void OpenPicker(PickerKind kind = PickerKind::kFiles) {
    PickerOffer offer;
    offer.kind = kind;
    Page()->OnFilePicker(1, ++last_request_, offer,
                         [this](const std::optional<PickedFiles>& files) {
                           answered_ = true;
                           answer_ = files;
                         });
    Run();
  }

  uint64_t last_request_ = 0;
  bool answered_ = false;
  std::optional<PickedFiles> answer_;
};

TEST_F(FileCommandsTest, ListsAndReadsDownloads) {
  Download("a.txt", "Hello");
  const CallAnswer list = Ask("download.list", In());
  EXPECT_EQ(EventsWith(list),
            (std::vector<std::string>{"download.started", "download.ended"}));
  EXPECT_EQ(list.value()["downloads"], Json::array({{{"download", 1},
                                                     {"tab", tab_},
                                                     {"name", "a.txt"},
                                                     {"type", "text/plain"},
                                                     {"url", "http://a/"},
                                                     {"state", "complete"},
                                                     {"size", 5}}}));
  EXPECT_EQ(Ask("download.read", In({{"download", 1}})).value(),
            Json({{"offset", 0}, {"file_size", 5}, {"text", "Hello"}}));
  const Json part =
      Ask("download.read", In({{"download", 1}, {"offset", 1}, {"size", 2}}))
          .value();
  EXPECT_EQ(part["text"], "el");
  EXPECT_EQ(part["next_offset"], 3);
  EXPECT_EQ(Ask("download.read", In({{"download", 1}, {"offset", 9}})).code(),
            "bad-parameters");
  EXPECT_EQ(Ask("download.remove", In({{"download", 1}})).code(), "");
  EXPECT_EQ(Ask("download.remove", In({{"download", 1}})).code(),
            "unknown-download");
  EXPECT_EQ(Ask("download.read", In({{"download", 1}})).code(),
            "unknown-download");
}

TEST_F(FileCommandsTest, AnswersAFilePicker) {
  OpenPicker();
  const CallAnswer answer =
      Ask("files.answer",
          In({{"picker", 1},
              {"files",
               {{{"name", "a.txt"}, {"text", "Hello"}, {"type", "text/plain"}},
                {{"name", "b.bin"}, {"base64", ToBase64("\xff\x01")}}}}}));
  EXPECT_EQ(answer.code(), "");
  EXPECT_EQ(EventsWith(answer).back(), "filepicker.ended");
  ASSERT_TRUE(answer_);
  ASSERT_EQ(answer_->size(), 2u);
  EXPECT_EQ((*answer_)[0]->content, "Hello");
  EXPECT_EQ((*answer_)[0]->type, "text/plain");
  EXPECT_EQ((*answer_)[1]->content, "\xff\x01");
  EXPECT_EQ(Ask("files.refuse", In({{"picker", 1}})).code(), "unknown-picker");
}

TEST_F(FileCommandsTest, SaysWhatIsWrongWithTheFiles) {
  OpenPicker(PickerKind::kFile);
  const auto code = [this](Json files) {
    return Ask("files.answer", In({{"picker", 1}, {"files", std::move(files)}}))
        .code();
  };
  const Json good = {{"name", "a"}, {"text", ""}};
  EXPECT_EQ(code(Json::array({{{"name", "a"}}})), "bad-parameters");
  EXPECT_EQ(
      code(Json::array({{{"name", "a"}, {"text", "x"}, {"base64", "eA=="}}})),
      "bad-parameters");
  EXPECT_EQ(code(Json::array({{{"name", "a"}, {"base64", "?"}}})),
            "bad-parameters");
  EXPECT_EQ(code(Json::array()), "no-files");
  EXPECT_EQ(code(Json::array({good, good})), "too-many-files");
  EXPECT_EQ(code(Json::array({{{"name", "a/b"}, {"text", ""}}})), "bad-name");
  EXPECT_FALSE(answered_) << "the page still waits";
  EXPECT_EQ(Ask("files.refuse", In({{"picker", 1}})).code(), "");
  EXPECT_TRUE(answered_);
  EXPECT_FALSE(answer_);
}

TEST_F(FileCommandsTest, ReadsAndWritesTheClipboard) {
  EXPECT_EQ(Ask("clipboard.read", In()).value(), Json({{"empty", true}}));
  EXPECT_EQ(
      Ask("clipboard.write", In({{"text", "a"}, {"html", "<b>a</b>"}})).code(),
      "");
  EXPECT_EQ(Ask("clipboard.read", In()).value(),
            Json({{"text", "a"}, {"html", "<b>a</b>"}}));
  ClipboardContents picture;
  picture.formats["image/png"] = "x";
  EXPECT_EQ(DescribeClipboard({&picture, false}).value,
            Json({{"formats", {"image/png"}}}));
}

TEST(DescribeChunkTest, TellsTextFromOtherBytes) {
  const auto describe = [](const std::string& bytes, uint64_t file_size) {
    return DescribeChunk({std::nullopt, bytes, file_size}, 0).value;
  };
  // Cut in the middle of a character, which comes with the next part.
  const Json cut = describe("caf\xc3", 5);
  EXPECT_EQ(cut["text"], "caf");
  EXPECT_EQ(cut["next_offset"], 3);
  // The same at the end of a file is not text.
  EXPECT_EQ(describe("caf\xc3", 4)["base64"], ToBase64("caf\xc3"));
  EXPECT_EQ(describe(std::string("a\0b", 3), 3)["base64"], "YQBi");
  EXPECT_EQ(describe("\xc3", 9)["base64"], "ww==");
  EXPECT_EQ(describe("ab\xff", 9)["base64"], ToBase64("ab\xff"));
  EXPECT_EQ(describe("", 0)["text"], "");
}

TEST(DescribePickerErrorTest, HasACodeForEveryError) {
  const std::vector<std::pair<PickerError, std::string>> codes = {
      {PickerError::kUnknownPicker, "unknown-picker"},
      {PickerError::kNoFiles, "no-files"},
      {PickerError::kTooManyFiles, "too-many-files"},
      {PickerError::kBadName, "bad-name"},
      {PickerError::kSameName, "same-name"},
      {PickerError::kSeveralFolders, "several-folders"},
      {PickerError::kTooDeep, "too-deep"},
  };
  for (const auto& [error, code] : codes) {
    EXPECT_EQ(DescribePickerError(error).error->code, code);
  }
}

}  // namespace
}  // namespace t1000
