// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/styles.h"

#include <set>
#include <utility>

namespace t1000 {
namespace {

std::string TextOf(const Json& object, const char* name) {
  const auto found = object.find(name);
  return found != object.end() && found->is_string() ? found->get<std::string>()
                                                     : "";
}

bool FlagOf(const Json& object, const char* name) {
  const auto found = object.find(name);
  return found != object.end() && found->is_boolean() && found->get<bool>();
}

Json ListOf(const Json& object, const char* name) {
  const auto found = object.find(name);
  return found != object.end() && found->is_array() ? *found : Json::array();
}

Json ObjectOf(const Json& object, const char* name) {
  const auto found = object.find(name);
  return found != object.end() && found->is_object() ? *found : Json::object();
}

// Whether an element takes this from the one around it if nobody sets it.
bool IsInheritable(const std::string& name) {
  static const std::set<std::string> kNames = {
      "border-collapse", "border-spacing", "caption-side", "caret-color",
      "color",           "cursor",         "direction",    "empty-cells",
      "hyphens",         "letter-spacing", "line-height",  "orphans",
      "overflow-wrap",   "pointer-events", "quotes",       "tab-size",
      "text-align",      "text-indent",    "text-shadow",  "text-transform",
      "visibility",      "white-space",    "widows",       "word-break",
      "word-spacing",    "writing-mode",   "color-scheme", "user-select"};
  return kNames.contains(name) || name == "font" || name.starts_with("font-") ||
         name.starts_with("list-style") || name.starts_with("--");
}

// The declaration of a property that counts.
struct Winner {
  std::string declared;
  std::string rule;
  std::string at;
  bool is_important = false;
  bool is_inherited = false;
  // Not told, but it keeps the element from inheriting something.
  bool is_browser = false;
};
using Winners = std::map<std::string, Winner>;

// Where a rule comes from.
struct Origin {
  std::string selector;
  const StyleSheet* sheet = nullptr;  // Null if it has none, or is not known.
  bool is_browser = false;            // Of the browser itself.
};

// The line in the file, of a declaration.
std::string PlaceOf(const Origin& origin, const Json& property) {
  if (!origin.sheet || origin.sheet->url.empty()) {
    return "";
  }
  const Json::json_pointer line("/range/startLine");
  if (!property.contains(line) || !property[line].is_number_integer()) {
    return origin.sheet->url;
  }
  return origin.sheet->url + ":" +
         std::to_string(origin.sheet->start_line + property[line].get<int>() +
                        1);
}

// Takes the declarations of |style| that beat those before.
void Take(const Json& style, const Origin& origin, Winners& winners) {
  for (const Json& property : ListOf(style, "cssProperties")) {
    // Those without a text are the parts of a shorthand. But in the browser's
    // own rules none has one.
    if (!property.is_object() || FlagOf(property, "disabled") ||
        FlagOf(property, "implicit") ||
        (!origin.is_browser && !property.contains("text")) ||
        (property.contains("parsedOk") && !FlagOf(property, "parsedOk"))) {
      continue;
    }
    const std::string name = TextOf(property, "name");
    const bool is_important = FlagOf(property, "important");
    const auto before = winners.find(name);
    if (before != winners.end() && before->second.is_important &&
        !is_important) {
      continue;
    }
    winners[name] = {TextOf(property, "value"),
                     origin.selector,
                     PlaceOf(origin, property),
                     is_important,
                     false,
                     origin.is_browser};
  }
}

// What the page says about one element. |styles| has its "matchedCSSRules", the
// weakest first, and its "inlineStyle".
Winners FindWinners(const Json& styles, const StyleSheets& sheets) {
  Winners winners;
  Take(ObjectOf(styles, "attributesStyle"), {"attributes"}, winners);
  for (const Json& match : ListOf(styles, "matchedCSSRules")) {
    const Json rule = match.is_object() ? ObjectOf(match, "rule") : Json();
    if (!rule.is_object()) {
      continue;
    }
    if (TextOf(rule, "origin") == "user-agent") {
      Take(ObjectOf(rule, "style"), {"", nullptr, true}, winners);
      continue;
    }
    const auto sheet = sheets.find(TextOf(rule, "styleSheetId"));
    Take(ObjectOf(rule, "style"),
         {TextOf(ObjectOf(rule, "selectorList"), "text"),
          sheet == sheets.end() ? nullptr : &sheet->second},
         winners);
  }
  Take(ObjectOf(styles, "inlineStyle"), {"style"}, winners);
  return winners;
}

std::map<std::string, std::string> ReadComputed(const Json& computed) {
  std::map<std::string, std::string> values;
  for (const Json& property : ListOf(computed, "computedStyle")) {
    if (property.is_object()) {
      values[TextOf(property, "name")] = TextOf(property, "value");
    }
  }
  return values;
}

}  // namespace

std::vector<ElementStyle> FindStyles(const Json& matched,
                                     const Json& computed,
                                     const StyleSheets& sheets,
                                     const std::vector<std::string>& wanted) {
  Winners winners = FindWinners(matched, sheets);
  // The nearest one first.
  for (const Json& around : ListOf(matched, "inherited")) {
    if (!around.is_object()) {
      continue;
    }
    for (auto& [name, winner] : FindWinners(around, sheets)) {
      if (IsInheritable(name)) {
        winner.is_inherited = !winner.is_browser;
        winners.try_emplace(name, std::move(winner));
      }
    }
  }
  const auto values = ReadComputed(computed);
  std::vector<ElementStyle> styles;
  const auto add = [&](const std::string& name) {
    const auto value = values.find(name);
    const auto winner = winners.find(name);
    ElementStyle style;
    style.name = name;
    if (winner != winners.end()) {
      style.rule = winner->second.rule;
      style.at = winner->second.at;
      style.is_inherited = winner->second.is_inherited;
      style.value = winner->second.declared;
    }
    // A shorthand has only what was declared.
    if (value != values.end()) {
      style.value = value->second;
    }
    styles.push_back(std::move(style));
  };
  if (wanted.empty()) {
    for (const auto& [name, winner] : winners) {
      // Variables show in the values of the others.
      if (!winner.is_browser && !name.starts_with("--")) {
        add(name);
      }
    }
  }
  for (const std::string& name : wanted) {
    add(name);
  }
  return styles;
}

}  // namespace t1000
