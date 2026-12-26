// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/dialogs.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>

namespace t1000 {
namespace {

class DialogReaderTest : public testing::Test {
 protected:
  void Open(const std::string& type,
            const std::string& text,
            const std::string& frame = "F") {
    EXPECT_FALSE(
        reader_.Hear("Page.javascriptDialogOpening",
                     {{"type", type}, {"message", text}, {"frameId", frame}}));
  }
  std::optional<AnsweredDialog> Close(bool result,
                                      const std::string& frame = "F") {
    return reader_.Hear("Page.javascriptDialogClosed",
                        {{"result", result}, {"frameId", frame}});
  }
  // As "KIND: TEXT -> ANSWER".
  std::string Ask(const std::string& type,
                  const std::string& text,
                  bool result) {
    Open(type, text);
    const auto dialog = Close(result);
    return dialog ? dialog->kind + ": " + dialog->text + " -> " + dialog->answer
                  : "nothing";
  }

  DialogReader reader_;
};

TEST_F(DialogReaderTest, TellsHowTheBrowserAnswered) {
  EXPECT_EQ(Ask("alert", "Hi", false), "alert: Hi -> ok");
  EXPECT_EQ(Ask("confirm", "Delete?", false), "confirm: Delete? -> cancel");
  EXPECT_EQ(Ask("confirm", "Delete?", true), "confirm: Delete? -> ok");
  EXPECT_EQ(Ask("prompt", "Name?", false), "prompt: Name? -> cancel");
  EXPECT_EQ(Ask("beforeunload", "", true), "leave:  -> leave");
  EXPECT_EQ(Ask("beforeunload", "", false), "leave:  -> stay");
}

TEST_F(DialogReaderTest, KeepsTheFramesApart) {
  Open("confirm", "one", "A");
  Open("alert", "two", "B");
  EXPECT_EQ(Close(false, "A")->text, "one");
  EXPECT_EQ(Close(false, "B")->text, "two");
  EXPECT_FALSE(Close(false, "A"));
}

TEST_F(DialogReaderTest, CutsALongText) {
  // Two bytes each, so the limit is in the middle of one with this start.
  std::string text = "a";
  while (text.size() < 2 * DialogReader::kMostText) {
    text += "\u00e4";
  }
  Open("alert", text);
  const auto dialog = Close(false);
  EXPECT_EQ(dialog->text, text.substr(0, DialogReader::kMostText - 1) + "...");
}

TEST_F(DialogReaderTest, TellsOfSoManyInOnePageOnly) {
  for (int i = 1; i < DialogReader::kMostOfAPage; ++i) {
    Open("alert", "again");
    EXPECT_FALSE(Close(false)->is_last);
  }
  Open("alert", "again");
  EXPECT_TRUE(Close(false)->is_last);
  EXPECT_EQ(Ask("alert", "again", false), "nothing");
  // Only a frame of the page has gone elsewhere.
  reader_.Hear("Page.frameNavigated",
               {{"frame", {{"id", "B"}, {"parentId", "F"}}}});
  EXPECT_EQ(Ask("alert", "again", false), "nothing");
  reader_.Hear("Page.frameNavigated", {{"frame", {{"id", "F"}}}});
  EXPECT_EQ(Ask("alert", "again", false), "alert: again -> ok");
}

TEST_F(DialogReaderTest, StandsStrangeEvents) {
  EXPECT_FALSE(reader_.Hear("Page.frameNavigated", Json::object()));
  EXPECT_FALSE(reader_.Hear("Page.javascriptDialogClosed", Json::object()));
  EXPECT_FALSE(reader_.Hear("Page.javascriptDialogOpening", Json::object()));
  EXPECT_FALSE(reader_.Hear("Page.loadEventFired", {{"timestamp", 1}}));
  const auto dialog =
      reader_.Hear("Page.javascriptDialogClosed", {{"result", 1}});
  ASSERT_TRUE(dialog);
  EXPECT_EQ(dialog->answer, "cancel");
}

}  // namespace
}  // namespace t1000
