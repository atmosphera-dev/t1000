// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/fields.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace t1000 {

const Json& Inside(const Json& json, std::initializer_list<const char*> path) {
  static const Json kNothing;
  const Json* place = &json;
  for (const char* const name : path) {
    const auto found = place->find(name);  // The end if it is no object.
    if (found == place->end()) {
      return kNothing;
    }
    place = &*found;
  }
  return *place;
}

std::string AsText(const Json& json) {
  return json.is_string() ? json.get<std::string>() : "";
}

bool AsFlag(const Json& json) {
  return json.is_boolean() && json.get<bool>();
}

double AsNumber(const Json& json) {
  return json.is_number() ? json.get<double>() : 0;
}

int AsInt(const Json& json) {
  const double number = std::trunc(AsNumber(json));
  return number >= std::numeric_limits<int>::min() &&
                 number <= std::numeric_limits<int>::max()
             ? static_cast<int>(number)
             : 0;
}

uint64_t AsCount(const Json& json) {
  constexpr double kMost = 9007199254740992;  // 2^53
  const double number = AsNumber(json);
  return number > 0 ? static_cast<uint64_t>(std::min(number, kMost)) : 0;
}

const Json& AsObject(const Json& json) {
  static const Json kNone = Json::object();
  return json.is_object() ? json : kNone;
}

const Json& AsList(const Json& json) {
  static const Json kNone = Json::array();
  return json.is_array() ? json : kNone;
}

}  // namespace t1000
