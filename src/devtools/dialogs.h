// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_DIALOGS_H_
#define T1000_DEVTOOLS_DIALOGS_H_

#include <map>
#include <optional>
#include <string>

#include "commands/json.h"

namespace t1000 {

// A dialog that a page opened, and what the browser said to it. Nobody else can
// answer it with Alloy 0.2.0: it is closed at once, in most cases with
// "cancel".
struct AnsweredDialog {
  // "alert", "confirm", "prompt", or "leave" for one that asks whether to leave
  // the page.
  std::string kind;
  std::string text;      // The start of a long one.
  std::string answer;    // "ok" or "cancel"; about leaving, "leave" or "stay".
  bool is_last = false;  // The page has opened so many that no more are told.
};

// Follows the dialogs of one tab in the events of its developer tools.
class DialogReader {
 public:
  // A page can open thousands in a moment. That must not drive out everything
  // else that is told of the session.
  static constexpr int kMostOfAPage = 50;
  static constexpr size_t kMostText = 2000;  // Bytes.

  // The dialog that is over with this event, if there is one to tell of.
  std::optional<AnsweredDialog> Hear(const std::string& method,
                                     const Json& parameters);

 private:
  std::map<std::string, AnsweredDialog> open_;  // By frame.
  int told_ = 0;                                // Of this page.
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_DIALOGS_H_
