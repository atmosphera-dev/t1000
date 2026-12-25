// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/schema_parts.h"

#include <limits>
#include <utility>

namespace t1000 {

Json ObjectSchema(Json properties, Json required) {
  return {{"type", "object"},
          {"properties", std::move(properties)},
          {"required", std::move(required)},
          {"additionalProperties", false}};
}

Json TextProperty(const std::string& description) {
  return {{"type", "string"}, {"description", description}};
}

Json FlagProperty(const std::string& description) {
  return {{"type", "boolean"}, {"description", description}};
}

Json NumberProperty(const std::string& description) {
  return {{"type", "integer"}, {"minimum", 0}, {"description", description}};
}

Json ListProperty(const std::string& description, Json items) {
  return {{"type", "array"},
          {"items", std::move(items)},
          {"description", description}};
}

Json SessionProperty() {
  return TextProperty("The session, as session.open returned it.");
}

Json TabProperty() {
  return TextProperty("The tab, as tab.open returned it.");
}

Json SizeProperty(const std::string& what, int standard) {
  return {{"type", "integer"},
          {"minimum", 1},
          {"maximum", std::numeric_limits<int>::max()},
          {"description", what + " of the page in pixels. Without it: " +
                              std::to_string(standard) + "."}};
}

}  // namespace t1000
