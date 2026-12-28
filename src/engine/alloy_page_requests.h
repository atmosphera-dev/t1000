// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_ALLOY_PAGE_REQUESTS_H_
#define T1000_ENGINE_ALLOY_PAGE_REQUESTS_H_

#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "core/task_queue.h"
#include "engine/dialogs.h"
#include "engine/page_requests.h"
#include "include/alloy/alloy_guest_integration.h"
#include "include/alloy/alloy_guest_session.h"

namespace t1000 {

// Takes the dialogs of pages, on a thread of the view's own. Alloy closes one
// when nobody has its request any more.
struct AlloyDialogs {
  std::function<void(CefRefPtr<AlloyGuestDialogRequest>)> opened;
  std::function<void(uint64_t request)> ended;  // Also of other requests.
};
PageDialog ReadDialog(AlloyGuestDialogRequest& request);
bool AnswerAlloyDialog(AlloyGuestDialogRequest& request,
                       bool accept,
                       const std::string& text);

// Sends what the pages of |view| ask to |requests|, on the core thread. Call it
// before the view goes anywhere. False if Alloy does not offer it; Alloy then
// refuses everything itself.
bool StartPageRequests(AlloyGuestView& view,
                       EngineViewId id,
                       std::shared_ptr<TaskQueue> core,
                       std::weak_ptr<PageRequests> requests,
                       AlloyDialogs dialogs);

// The kind of picker for one of Alloy's modes, or nothing if we cannot answer
// it: a page that wants to save through a picker, and pasted or dropped files.
std::optional<PickerKind> PickerKindFor(const std::string& mode);

// The MIME type a file name suggests.
std::string TypeForName(const std::string& name);

// The sum, or the largest number if it is larger than that.
uint64_t AddSizes(uint64_t a, uint64_t b);

// A clipboard version in the form Alloy wants: 32 hexadecimal digits.
std::string ClipboardSequence(uint64_t version);

}  // namespace t1000

#endif  // T1000_ENGINE_ALLOY_PAGE_REQUESTS_H_
