// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CHECK_GUEST_CHECK_H_
#define T1000_CHECK_GUEST_CHECK_H_

#include <functional>
#include <memory>

#include "alloy/abi_check.h"
#include "check/result.h"
#include "core/task_queue.h"
#include "engine/ad_lists.h"
#include "engine/cards.h"
#include "engine/engine.h"
#include "engine/landlock.h"

namespace t1000 {

// Starts one guest session, opens |options.url| in it if given, and closes it.
// Writes |options.screenshot| if given and the page has loaded.
// Blocks until Alloy has taken the session down, or gives up after the timeout.
// Makes no Alloy call when |abi| does not match. Without usable |lists| it goes
// on without them, and says so.
GuestCheckResult RunGuestCheck(const GuestCheckOptions& options,
                               const AbiStatus& abi,
                               const AdLists& lists,
                               const CardsConfig& cards);

// The same on any engine, but only takes the picture. Call it on the thread
// that runs |core|; it returns at once, and |done| is called once on that
// thread.
void StartGuestCheck(std::shared_ptr<TaskQueue> core,
                     Engine& engine,
                     const GuestCheckOptions& options,
                     const AbiStatus& abi,
                     std::function<void(const GuestCheckResult&)> done);

}  // namespace t1000

#endif  // T1000_CHECK_GUEST_CHECK_H_
