// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CHECK_GUEST_CHECK_H_
#define T1000_CHECK_GUEST_CHECK_H_

#include "alloy/abi_check.h"
#include "check/result.h"

namespace t1000 {

// Starts one guest session, opens |options.url| in it if given, and closes it.
// Blocks until Alloy has taken the session down, or gives up after the timeout.
// Makes no Alloy call when |abi| does not match.
GuestCheckResult RunGuestCheck(const GuestCheckOptions& options,
                               const AbiStatus& abi);

// The kernel's Landlock ABI, or 0 if it does not offer Landlock.
int ReadLandlockAbi();

}  // namespace t1000

#endif  // T1000_CHECK_GUEST_CHECK_H_
