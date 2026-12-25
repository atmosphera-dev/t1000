// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_ALLOY_PAGE_REQUESTS_H_
#define T1000_ENGINE_ALLOY_PAGE_REQUESTS_H_

#include <memory>
#include <optional>
#include <string>

#include "core/task_queue.h"
#include "engine/page_requests.h"
#include "include/alloy/alloy_guest_session.h"

namespace t1000 {

// Sends what the pages of |view| ask to |requests|, on the core thread. Call it
// before the view goes anywhere. False if Alloy does not offer it; Alloy then
// refuses everything itself.
bool StartPageRequests(AlloyGuestView& view,
                       EngineViewId id,
                       std::shared_ptr<TaskQueue> core,
                       std::weak_ptr<PageRequests> requests);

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
