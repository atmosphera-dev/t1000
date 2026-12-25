// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_JSON_H_
#define T1000_COMMANDS_JSON_H_

#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace t1000 {

using Json = nlohmann::json;

// Never fails: bytes that are not UTF-8 become U+FFFD.
std::string ToText(const Json& json);

// Nothing if |text| is not exactly one JSON value in UTF-8.
std::optional<Json> ParseJson(std::string_view text);

}  // namespace t1000

#endif  // T1000_COMMANDS_JSON_H_
