// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/open_dialog.h"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace t1000 {
namespace {

using Details = std::map<std::string, std::string>;

OpenDialog Open(DialogKind kind,
                const std::string& text,
                const std::string& suggestion = "") {
  return {"d-1", {7, kind, text, "http://a", suggestion}, 0, false};
}

TEST(OpenDialogTest, NamesWhatSomebodyCanSay) {
  EXPECT_STREQ(NameOfAnswer(DialogKind::kConfirm, true), "ok");
  EXPECT_STREQ(NameOfAnswer(DialogKind::kConfirm, false), "cancel");
  EXPECT_STREQ(NameOfAnswer(DialogKind::kPrompt, false), "cancel");
  EXPECT_STREQ(NameOfAnswer(DialogKind::kAlert, false), "ok");
  EXPECT_STREQ(NameOfAnswer(DialogKind::kLeave, true), "leave");
  EXPECT_STREQ(NameOfAnswer(DialogKind::kLeave, false), "stay");
}

TEST(OpenDialogTest, TellsOfADialog) {
  EXPECT_EQ(DescribeDialog(Open(DialogKind::kConfirm, "Sure?")),
            (Details{{"dialog", "d-1"},
                     {"kind", "confirm"},
                     {"text", "Sure?"},
                     {"origin", "http://a"}}));
  EXPECT_EQ(
      DescribeDialog(Open(DialogKind::kPrompt, "Name?", "Ann"))["suggestion"],
      "Ann");
}

TEST(OpenDialogTest, TellsWhoSaidWhat) {
  const OpenDialog prompt = Open(DialogKind::kPrompt, "Name?", "Ann");
  const Caller person{"viewer", CallerKind::kPerson};
  Details said = DescribeAnswer(prompt, {true, "Bob"}, person);
  EXPECT_EQ(said["answer"], "ok");
  EXPECT_EQ(said["entered"], "Bob");
  EXPECT_EQ(said["by"], "viewer");
  EXPECT_EQ(said["by_kind"], "person");
  EXPECT_EQ(DescribeAnswer(prompt, {true, {}}, person)["entered"], "Ann");
  EXPECT_FALSE(
      DescribeAnswer(prompt, {false, "x"}, person).contains("entered"));
}

TEST(OpenDialogTest, CutsLongTextsBetweenLetters) {
  EXPECT_EQ(Shortened("abc", 3), "abc");
  EXPECT_EQ(Shortened("abcd", 3), "abc...");
  EXPECT_EQ(Shortened("a\xC3\xA9z", 2), "a...");
  const std::string text(10000, 'x');
  EXPECT_LT(DescribeDialog(Open(DialogKind::kAlert, text))["text"].size(),
            2100U);
}

}  // namespace
}  // namespace t1000
