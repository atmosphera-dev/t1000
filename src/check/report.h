// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CHECK_REPORT_H_
#define T1000_CHECK_REPORT_H_

#include <string>
#include <string_view>

#include "check/result.h"

namespace t1000 {

// |text| as a quoted JSON string. Invalid UTF-8 becomes U+FFFD. Control
// characters are escaped, so it is also safe to print page-supplied text to a
// terminal this way.
std::string JsonString(std::string_view text);

std::string TextReport(const GuestCheckResult& result);

// One JSON object on one line.
std::string JsonReport(const GuestCheckResult& result);

}  // namespace t1000

#endif  // T1000_CHECK_REPORT_H_
