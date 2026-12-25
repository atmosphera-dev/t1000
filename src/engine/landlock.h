// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_LANDLOCK_H_
#define T1000_ENGINE_LANDLOCK_H_

namespace t1000 {

// Alloy's write protection needs this Landlock ABI.
inline constexpr int kRequiredLandlockAbi = 3;

// The kernel's Landlock ABI, or 0 if it does not offer Landlock.
int ReadLandlockAbi();

}  // namespace t1000

#endif  // T1000_ENGINE_LANDLOCK_H_
