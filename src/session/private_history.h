// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_PRIVATE_HISTORY_H_
#define T1000_SESSION_PRIVATE_HISTORY_H_

#include <functional>
#include <memory>

#include "devtools/channel.h"

namespace t1000 {

// The browser keeps the pages that a tab showed under a blindfold in the tab's
// history. Not only agents could go back to them, but also the page itself. So
// after each blindfold all of the history is removed but the page that is open.
//
// |done| hears whether that is confirmed. If not, try again: the browser
// refuses while the tab is on its way to a page in its history, and a page that
// arrives in between makes it uncertain what was removed. |done| may never be
// called.
void ClearHistory(ToolsChannel& tools, std::function<void(bool)> done);

// Whether |answer|, to Page.getNavigationHistory, says that nobody can go
// anywhere from the page that is open.
bool HasOnePageAtMost(const ToolsAnswer& answer);

}  // namespace t1000

#endif  // T1000_SESSION_PRIVATE_HISTORY_H_
