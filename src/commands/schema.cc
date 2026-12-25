// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/schema.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <string_view>

namespace t1000 {
namespace {

std::string Quote(const std::string& text) {
  return ToText(Json(text));
}

// The first key of |object| that is not in |known|, or nothing.
std::optional<std::string> FindUnknownKey(
    const Json& object,
    std::initializer_list<std::string_view> known) {
  for (const auto& [key, value] : object.items()) {
    if (std::find(known.begin(), known.end(), key) == known.end()) {
      return key;
    }
  }
  return std::nullopt;
}

bool IsListOfStrings(const Json& json) {
  return json.is_array() &&
         std::all_of(json.begin(), json.end(),
                     [](const Json& item) { return item.is_string(); });
}

bool IsNegative(const Json& integer) {
  return !integer.is_number_unsigned() && integer.get<int64_t>() < 0;
}

// Compares any two integers JSON can hold, from -2^63 to 2^64-1.
bool IsLess(const Json& a, const Json& b) {
  if (IsNegative(a) != IsNegative(b)) {
    return IsNegative(a);
  }
  return IsNegative(a) ? a.get<int64_t>() < b.get<int64_t>()
                       : a.get<uint64_t>() < b.get<uint64_t>();
}

// The same number as an integer, or |number| itself if it is not a whole one or
// has no integer type that holds it.
Json ToInteger(const Json& number) {
  const double value = number.get<double>();
  if (std::trunc(value) != value || value < -0x1p63 || value >= 0x1p64) {
    return number;
  }
  return value < 0 ? Json(static_cast<int64_t>(value))
                   : Json(static_cast<uint64_t>(value));
}

bool HasType(const Json& value, const std::string& type) {
  return (type == "string" && value.is_string()) ||
         (type == "integer" && value.is_number_integer()) ||
         (type == "boolean" && value.is_boolean()) ||
         (type == "array" && value.is_array());
}

std::string WithArticle(const std::string& type) {
  return type == "array"     ? "a list of objects"
         : type == "integer" ? "an integer"
                             : "a " + type;
}

std::optional<std::string> FindPropertyProblem(const Json& property) {
  if (!property.is_object()) {
    return "is not an object";
  }
  if (const auto key = FindUnknownKey(
          property,
          {"type", "description", "enum", "minimum", "maximum", "items"})) {
    return "uses " + Quote(*key) + ", which T1000 does not support";
  }
  const Json type = property.value("type", Json());
  if (type != "string" && type != "integer" && type != "boolean" &&
      type != "array") {
    return "needs a \"type\": \"string\", \"integer\", \"boolean\" or "
           "\"array\"";
  }
  if (property.contains("items") != (type == "array")) {
    return "has \"items\" without being an array, or is one without them";
  }
  if (type == "array") {
    if (const auto problem = FindSchemaProblem(property["items"])) {
      return "has \"items\" with a problem: " + *problem;
    }
  }
  if (property.contains("description") &&
      !property["description"].is_string()) {
    return "has a \"description\" that is not a string";
  }
  if (property.contains("enum") &&
      (type != "string" || !IsListOfStrings(property["enum"]) ||
       property["enum"].empty())) {
    return "has an \"enum\" that is not a list of strings for a string";
  }
  for (const char* limit : {"minimum", "maximum"}) {
    if (property.contains(limit) &&
        (type != "integer" || !property[limit].is_number_integer())) {
      return "has a \"" + std::string(limit) +
             "\" that is not an integer for an integer";
    }
  }
  return std::nullopt;
}

std::optional<std::string> FindRequiredProblem(const Json& schema) {
  if (!schema.contains("required")) {
    return std::nullopt;
  }
  if (!IsListOfStrings(schema["required"])) {
    return "\"required\" is not a list of names";
  }
  for (const Json& name : schema["required"]) {
    if (!schema["properties"].contains(name.get<std::string>())) {
      return "\"required\" names " + ToText(name) +
             ", which is not in \"properties\"";
    }
  }
  return std::nullopt;
}

std::string ListNames(const Json& properties) {
  std::string names;
  for (const auto& [name, property] : properties.items()) {
    names += (names.empty() ? "" : ", ") + name;
  }
  return names;
}

std::string DescribeUnknown(const std::string& name, const Json& properties) {
  return "There is no parameter " + Quote(name) + ". " +
         (properties.empty()
              ? "This command takes none."
              : "This command takes: " + ListNames(properties) + ".");
}

std::optional<std::string> FindItemProblem(const Json& schema,
                                           const Json& items) {
  for (size_t i = 0; i < items.size(); ++i) {
    if (const auto problem = FindParameterProblem(schema, items[i])) {
      return "is wrong in item " + std::to_string(i + 1) + ": " +
             (problem->field.empty() ? "It must be an object."
                                     : problem->message);
    }
  }
  return std::nullopt;
}

// What is wrong with the value of the parameter, as the end of a sentence.
std::optional<std::string> FindValueProblem(const Json& property,
                                            const Json& value) {
  const std::string type = property["type"];
  if (!HasType(value, type)) {
    return "must be " + WithArticle(type);
  }
  if (type == "array") {
    return FindItemProblem(property["items"], value);
  }
  if (property.contains("enum")) {
    const Json& allowed = property["enum"];
    if (std::find(allowed.begin(), allowed.end(), value) == allowed.end()) {
      return "must be one of " + ToText(allowed);
    }
  }
  if (property.contains("minimum") && IsLess(value, property["minimum"])) {
    return "must be at least " + ToText(property["minimum"]);
  }
  if (property.contains("maximum") && IsLess(property["maximum"], value)) {
    return "must be at most " + ToText(property["maximum"]);
  }
  return std::nullopt;
}

}  // namespace

std::optional<std::string> FindSchemaProblem(const Json& schema) {
  if (!schema.is_object() || schema.value("type", Json()) != "object") {
    return "the schema is not a JSON object with \"type\": \"object\"";
  }
  if (const auto key = FindUnknownKey(
          schema, {"type", "properties", "required", "additionalProperties"})) {
    return "the schema uses " + Quote(*key) + ", which T1000 does not support";
  }
  if (schema.value("additionalProperties", Json()) != false) {
    return "the schema needs \"additionalProperties\": false, because T1000 "
           "refuses unknown parameters";
  }
  if (!schema.contains("properties") || !schema["properties"].is_object()) {
    return "the schema needs \"properties\", an object";
  }
  for (const auto& [name, property] : schema["properties"].items()) {
    if (const auto problem = FindPropertyProblem(property)) {
      return "the property " + Quote(name) + " " + *problem;
    }
  }
  return FindRequiredProblem(schema);
}

void MakeWholeNumbersIntegers(const Json& schema, Json& parameters) {
  if (!parameters.is_object()) {
    return;
  }
  for (const auto& [name, property] : schema["properties"].items()) {
    const auto found = parameters.find(name);
    if (found == parameters.end()) {
      continue;
    }
    if (property["type"] == "integer" && found->is_number_float()) {
      *found = ToInteger(*found);
    } else if (property["type"] == "array" && found->is_array()) {
      for (Json& item : *found) {
        MakeWholeNumbersIntegers(property["items"], item);
      }
    }
  }
}

std::optional<ParameterProblem> FindParameterProblem(const Json& schema,
                                                     const Json& parameters) {
  if (!parameters.is_object()) {
    return ParameterProblem{"", "The parameters must be a JSON object."};
  }
  const Json& properties = schema["properties"];
  for (const auto& [name, value] : parameters.items()) {
    if (!properties.contains(name)) {
      return ParameterProblem{name, DescribeUnknown(name, properties)};
    }
  }
  for (const Json& required : schema.value("required", Json::array())) {
    const std::string name = required;
    if (!parameters.contains(name)) {
      return ParameterProblem{name,
                              "The parameter " + Quote(name) + " is missing."};
    }
  }
  for (const auto& [name, value] : parameters.items()) {
    if (const auto problem = FindValueProblem(properties[name], value)) {
      return ParameterProblem{name, "The parameter " + Quote(name) + " " +
                                        *problem +
                                        (problem->ends_with('.') ? "" : ".")};
    }
  }
  return std::nullopt;
}

}  // namespace t1000
