// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/click_note.h"

#include <gtest/gtest.h>

#include <string>

namespace t1000 {
namespace {

using Hit = ClickHits::Hit;

const Hit kButton{true, "<button>"};
const Hit kTip{false, "<div id=\"tip\">"};
const Hit kPage{false, "<body>"};

// Whether the note on |hits| has |part| in it.
testing::AssertionResult Says(const ClickHits& hits, const std::string& part) {
  const std::string note = NoteOnClick(hits).value_or("nothing");
  return note.find(part) != std::string::npos
             ? testing::AssertionSuccess()
             : testing::AssertionFailure() << note;
}

TEST(ClickNoteTest, SaysNothingIfTheElementGotIt) {
  EXPECT_EQ(NoteOnClick({kButton, kButton, {kButton}}), std::nullopt);
  // A click on a label is one on its field, too.
  EXPECT_EQ(NoteOnClick({kTip, kTip, {kTip, kButton}}), std::nullopt);
}

TEST(ClickNoteTest, NamesWhatGotItInstead) {
  EXPECT_TRUE(Says({kTip, kTip, {kTip}},
                   "<div id=\"tip\"> got the click, and not the element"));
}

TEST(ClickNoteTest, TellsWhereTheButtonWentDownAndUp) {
  const std::string note =
      "down on <button>, but up on <body>, so the element got no click";
  EXPECT_TRUE(Says({kButton, kPage, {}}, note));
  // Browsers make it a click on what has both of them in it.
  EXPECT_TRUE(Says({kButton, kPage, {kPage}}, note));
  EXPECT_TRUE(Says({kTip, kButton, {}},
                   "down on <div id=\"tip\">, but up on <button>, so"));
}

TEST(ClickNoteTest, SaysWhenThereWasNoClickAtAll) {
  EXPECT_TRUE(Says({kButton, kButton, {}}, "may be disabled"));
  EXPECT_TRUE(Says({}, "has not noticed"));
}

}  // namespace
}  // namespace t1000
