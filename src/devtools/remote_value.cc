// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/remote_value.h"

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <system_error>

namespace t1000 {
namespace {

std::string TextOf(const Json& object, const char* name) {
  const auto found = object.find(name);
  return found != object.end() && found->is_string() ? found->get<std::string>()
                                                     : "";
}

// One of the properties in a preview.
std::string DescribeProperty(const Json& property) {
  const std::string type = TextOf(property, "type");
  const std::string value = TextOf(property, "value");
  if (type == "string") {
    return "\"" + value + "\"";
  }
  return type == "function" ? "function" : value.empty() ? type : value;
}

std::string DescribePreview(const Json& preview);

// A key or value of a collection, which has a preview of its own.
std::string DescribeEntry(const Json& entry, const char* name) {
  const auto part = entry.find(name);
  if (part == entry.end() || !part->is_object()) {
    return "";
  }
  const std::string type = TextOf(*part, "type");
  if (type == "object" && TextOf(*part, "subtype") != "null") {
    return DescribePreview(*part);
  }
  const std::string text = TextOf(*part, "description");
  return type == "string"     ? "\"" + text + "\""
         : type == "function" ? "function"
         : text.empty()       ? type
                              : text;
}

std::string DescribePreview(const Json& preview) {
  const bool is_list = TextOf(preview, "subtype") == "array";
  std::string text;
  const auto add = [&text](const std::string& part) {
    text += (text.empty() ? "" : ", ") + part;
  };
  for (const Json& property : preview.value("properties", Json::array())) {
    if (property.is_object()) {
      add((is_list ? "" : TextOf(property, "name") + ": ") +
          DescribeProperty(property));
    }
  }
  for (const Json& entry : preview.value("entries", Json::array())) {
    if (entry.is_object() && entry.contains("value")) {
      const std::string value = DescribeEntry(entry, "value");
      add(entry.contains("key") ? DescribeEntry(entry, "key") + " => " + value
                                : value);
    }
  }
  if (preview.value("overflow", false)) {
    add("...");
  }
  const std::string name = TextOf(preview, "description");
  const std::string inside = is_list ? "[" + text + "]" : "{" + text + "}";
  return name.empty() || name == "Object" || is_list ? inside
                                                     : name + " " + inside;
}

// The number at the start of |text|, as parseInt() and parseFloat() find it.
std::string NumberIn(const std::string& text, bool is_whole) {
  const size_t start = text.find_first_not_of(" \t\n\r\v\f");
  if (start == std::string::npos) {
    return "NaN";
  }
  const bool has_sign = text[start] == '+' || text[start] == '-';
  const std::string sign = text[start] == '-' ? "-" : "";
  const std::string digits = text.substr(start + (has_sign ? 1 : 0));
  if (!is_whole && digits.starts_with("Infinity")) {
    return sign + "Infinity";
  }
  // C++ also knows "inf", "nan" and a second sign.
  const bool begins_well =
      !digits.empty() && (std::isdigit(static_cast<unsigned char>(digits[0])) ||
                          (!is_whole && digits[0] == '.'));
  double number = 0;
  const auto read = std::from_chars(
      digits.data(), digits.data() + digits.size(), number,
      is_whole ? std::chars_format::fixed : std::chars_format::general);
  if (!begins_well || read.ec != std::errc()) {
    return "NaN";
  }
  const double whole = std::trunc(number);
  if ((is_whole || whole == number) && whole < 1e15) {
    return sign + std::to_string(static_cast<long long>(whole));
  }
  return sign + Json(is_whole ? whole : number).dump();
}

}  // namespace

std::string DescribeRemote(const Json& value) {
  if (!value.is_object()) {
    return "";
  }
  const std::string subtype = TextOf(value, "subtype");
  if (subtype != "error" && subtype != "node" && value.contains("preview") &&
      value["preview"].is_object()) {
    return DescribePreview(value["preview"]);
  }
  if (const auto plain = value.find("value"); plain != value.end()) {
    return plain->is_string() ? plain->get<std::string>() : ToText(*plain);
  }
  for (const char* name : {"unserializableValue", "description", "type"}) {
    if (const std::string text = TextOf(value, name); !text.empty()) {
      return text;
    }
  }
  return "";
}

std::string DescribeArguments(const Json& arguments) {
  if (!arguments.is_array() || arguments.empty()) {
    return "";
  }
  size_t next = 1;
  std::string text = DescribeRemote(arguments[0]);
  if (arguments.size() > 1 && TextOf(arguments[0], "type") == "string") {
    std::string filled;
    for (size_t i = 0; i < text.size(); ++i) {
      const char kind = text[i] == '%' && i + 1 < text.size() ? text[i + 1] : 0;
      if (kind == '%') {
        filled += '%';
        ++i;
      } else if (kind != 0 && next < arguments.size() &&
                 std::string("sdifoOc").find(kind) != std::string::npos) {
        // "%c" is only about how it looks.
        const std::string value = DescribeRemote(arguments[next++]);
        filled += kind == 'c'                  ? ""
                  : kind == 'd' || kind == 'i' ? NumberIn(value, true)
                  : kind == 'f'                ? NumberIn(value, false)
                                               : value;
        ++i;
      } else {
        filled += text[i];
      }
    }
    text = filled;
  }
  for (; next < arguments.size(); ++next) {
    text += " " + DescribeRemote(arguments[next]);
  }
  return text;
}

}  // namespace t1000
