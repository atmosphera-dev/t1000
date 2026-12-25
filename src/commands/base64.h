// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_BASE64_H_
#define T1000_COMMANDS_BASE64_H_

#include <optional>
#include <string>
#include <string_view>

namespace t1000 {

// The usual alphabet, with padding.
std::string ToBase64(std::string_view bytes);

// Nothing if |text| is not base64. Padding may be missing, and line breaks and
// spaces do not count.
std::optional<std::string> FromBase64(std::string_view text);

}  // namespace t1000

#endif  // T1000_COMMANDS_BASE64_H_
