// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_DIALOGS_H_
#define T1000_ENGINE_DIALOGS_H_

#include <cstdint>
#include <string>

namespace t1000 {

enum class DialogKind {
  kAlert,
  kConfirm,
  kPrompt,
  kLeave,  // Whether to leave the page, or to load it again.
};

// A dialog that a page has opened. The page stands still until it is answered.
// All of it comes from the page, so none of it is to be believed.
struct PageDialog {
  uint64_t id = 0;  // Unique in the view.
  DialogKind kind = DialogKind::kAlert;
  std::string text;        // "" for kLeave.
  std::string origin;      // Of the frame that asks; this is from the browser.
  std::string suggestion;  // What a kPrompt has in its field.
};

}  // namespace t1000

#endif  // T1000_ENGINE_DIALOGS_H_
