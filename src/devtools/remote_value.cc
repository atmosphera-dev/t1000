// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/remote_value.h"

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <system_error>
#include <utility>
#include <vector>

#include "devtools/fields.h"

namespace t1000 {
namespace {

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
  const Json& part = Inside(entry, {name});
  if (!part.is_object()) {
    return "";
  }
  const std::string type = TextOf(part, "type");
  if (type == "object" && TextOf(part, "subtype") != "null") {
    return DescribePreview(part);
  }
  const std::string text = TextOf(part, "description");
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
  for (const Json& property : ListOf(preview, "properties")) {
    if (property.is_object()) {
      add((is_list ? "" : TextOf(property, "name") + ": ") +
          DescribeProperty(property));
    }
  }
  for (const Json& entry : ListOf(preview, "entries")) {
    if (entry.is_object() && entry.contains("value")) {
      const std::string value = DescribeEntry(entry, "value");
      add(entry.contains("key") ? DescribeEntry(entry, "key") + " => " + value
                                : value);
    }
  }
  if (FlagOf(preview, "overflow")) {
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

// |format| with the |arguments| from |next| on, as console.log() puts them in.
// The text for a "%s" may have places for others itself.
std::string Fill(std::string format, const Json& arguments, size_t& next) {
  std::string filled;
  // The texts that are not at their end yet, and how far they are.
  std::vector<std::pair<std::string, size_t>> open;
  open.emplace_back(std::move(format), 0);
  while (!open.empty()) {
    auto& [text, place] = open.back();
    if (place >= text.size()) {
      open.pop_back();
      continue;
    }
    const char letter = text[place];
    const char kind =
        letter == '%' && place + 1 < text.size() ? text[place + 1] : '\0';
    const bool takes_one =
        kind != '\0' && next < arguments.size() &&
        std::string("sdifoOc").find(kind) != std::string::npos;
    place += kind == '%' || takes_one ? 2 : 1;
    if (!takes_one) {
      filled += letter;
      continue;
    }
    std::string value = DescribeRemote(arguments[next++]);
    if (kind == 's') {
      open.emplace_back(std::move(value), 0);
    } else if (kind != 'c') {  // That is only about how it looks.
      filled += kind == 'd' || kind == 'i' ? NumberIn(value, true)
                : kind == 'f'              ? NumberIn(value, false)
                                           : value;
    }
  }
  return filled;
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
    return plain->is_string() ? AsText(*plain) : ToText(*plain);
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
  std::string text;
  if (arguments.size() > 1 && TextOf(arguments[0], "type") == "string") {
    text = Fill(DescribeRemote(arguments[0]), arguments, next);
  } else {
    text = DescribeRemote(arguments[0]);
  }
  for (; next < arguments.size(); ++next) {
    text += " " + DescribeRemote(arguments[next]);
  }
  return text;
}

}  // namespace t1000
