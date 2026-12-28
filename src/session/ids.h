// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_IDS_H_
#define T1000_SESSION_IDS_H_

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace t1000 {

// 128 bits, so that nobody can guess a handle.
using HandleBytes = std::array<uint8_t, 16>;

// |prefix| and the bytes in hexadecimal.
std::string FormatHandle(std::string_view prefix, const HandleBytes& bytes);

// Handles from the kernel's random numbers. The prefix ("s-", "t-", "p-", "l-"
// or "d-") tells a reader what a handle is for.
std::string NewSessionHandle();
std::string NewTabHandle();
std::string NewPopupHandle();
std::string NewLoginHandle();
std::string NewDialogHandle();

// For SessionOptions. Short enough to write down, and never 0.
uint64_t NewSeed();

}  // namespace t1000

#endif  // T1000_SESSION_IDS_H_
