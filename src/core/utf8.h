// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CORE_UTF8_H_
#define T1000_CORE_UTF8_H_

#include <cstddef>
#include <string_view>

namespace t1000 {

bool IsUtf8(std::string_view text);

// How many bytes at the start of |text| are whole and valid characters.
size_t ValidUtf8Size(std::string_view text);

// Whether |text| is a character that lacks its end.
bool IsCutCharacter(std::string_view text);

// How long UTF-8 text is in UTF-16, in which pages count.
size_t CountUtf16(std::string_view text);

}  // namespace t1000

#endif  // T1000_CORE_UTF8_H_
