// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_OPEN_DIALOG_H_
#define T1000_SESSION_OPEN_DIALOG_H_

#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "engine/dialogs.h"
#include "session/caller.h"

namespace t1000 {

// A dialog that waits for an answer in a tab. The page can open another one
// right after it.
struct OpenDialog {
  std::string handle;
  PageDialog dialog;
  uint64_t period = 0;           // In which it opened, see session/periods.h.
  std::optional<bool> answer{};  // What the engine was told to say.
};

// What somebody says to a dialog.
struct DialogAnswer {
  bool accept = false;
  // For a prompt that is accepted. Nothing: what the page suggests.
  std::optional<std::string> text;
};

enum class DialogError {
  kUnknownTab,
  kNotReady,  // The tab is still opening.
  kClosed,    // The session or the tab was closed.
  kNone,      // There is no dialog, or it has just ended.
  kOther,     // There is another one than the one that was meant.
  kPrivate,   // It is from under a blindfold, so it is for people.
};

struct DialogResult {
  std::optional<DialogError> error;
  std::string answer;                    // See NameOfAnswer().
  std::optional<std::string> entered{};  // Into a prompt.
};

// "alert", "confirm", "prompt" or "leave".
const char* NameOf(DialogKind kind);
// "ok" or "cancel"; about leaving, "leave" or "stay". An alert has only one
// button.
const char* NameOfAnswer(DialogKind kind, bool accept);

// What gets into a prompt, or nothing for any other answer or dialog.
std::optional<std::string> TextEntered(const PageDialog& dialog,
                                       const DialogAnswer& answer);

// The start of a |text| that is longer than |most| bytes, with "...".
std::string Shortened(const std::string& text, size_t most);

// For the events about it. Long texts are cut.
std::map<std::string, std::string> DescribeDialog(const OpenDialog& open);
// The same with what |caller| has said to it.
std::map<std::string, std::string> DescribeAnswer(const OpenDialog& open,
                                                  const DialogAnswer& answer,
                                                  const Caller& caller);

}  // namespace t1000

#endif  // T1000_SESSION_OPEN_DIALOG_H_
