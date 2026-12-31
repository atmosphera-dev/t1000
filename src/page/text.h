// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Small helpers for text in UTF-8.
#ifndef T1000_PAGE_TEXT_H_
#define T1000_PAGE_TEXT_H_

#include <cstddef>
#include <string>
#include <string_view>

namespace t1000 {

size_t CountCharacters(std::string_view text);

// The first |count| characters.
std::string_view FirstCharacters(std::string_view text, size_t count);

// On one line: every run of white space and control characters is one space,
// and there is none at the ends.
std::string Squeeze(std::string_view text);

// In double quotes, on one line, with \" \\ and \n for what they stand for.
std::string Quote(std::string_view text);

// What tells best where a link leads: the last part of the path of |url|, or
// else its fragment or host. "" if it leads to no page.
std::string EndOfAddress(std::string_view url);

// Whether |part| is in |text| as whole words. Both must be squeezed.
bool HasWords(std::string_view text, std::string_view part);

// Without a needless fraction: "3", "0.4".
std::string FormatNumber(double number);

}  // namespace t1000

#endif  // T1000_PAGE_TEXT_H_
