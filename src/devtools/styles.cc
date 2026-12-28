// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/styles.h"

#include <algorithm>
#include <compare>
#include <cstddef>
#include <memory>
#include <set>
#include <utility>

#include "devtools/fields.h"

namespace t1000 {
namespace {

// Whether an element takes this from the one around it if nobody sets it. The
// tools do not tell, so this is Chromium's list, without what only its own
// pages use.
bool IsInheritable(const std::string& name) {
  static const std::set<std::string> kNames = {
      "accent-color",
      "border-collapse",
      "border-spacing",
      "caption-side",
      "caret-color",
      "clip-rule",
      "color",
      "color-interpolation",
      "color-interpolation-filters",
      "color-rendering",
      "color-scheme",
      "cursor",
      "direction",
      "dominant-baseline",
      "dynamic-range-limit",
      "empty-cells",
      "fill",
      "fill-opacity",
      "fill-rule",
      "forced-color-adjust",
      "hyphenate-character",
      "hyphenate-limit-chars",
      "hyphens",
      "image-orientation",
      "image-rendering",
      "interactivity",
      "letter-spacing",
      "line-break",
      "line-height",
      "marker",
      "marker-end",
      "marker-mid",
      "marker-start",
      "math-depth",
      "math-shift",
      "math-style",
      "orphans",
      "overflow-wrap",
      "paint-order",
      "pointer-events",
      "print-color-adjust",
      "quotes",
      "ruby-align",
      "ruby-overhang",
      "ruby-position",
      "scrollbar-color",
      "shape-rendering",
      "speak",
      "stroke",
      "stroke-dasharray",
      "stroke-dashoffset",
      "stroke-linecap",
      "stroke-linejoin",
      "stroke-miterlimit",
      "stroke-opacity",
      "stroke-width",
      "tab-size",
      "text-align",
      "text-align-last",
      "text-anchor",
      "text-autospace",
      "text-box-edge",
      "text-combine-upright",
      "text-decoration-skip-ink",
      "text-emphasis",
      "text-emphasis-color",
      "text-emphasis-position",
      "text-emphasis-style",
      "text-indent",
      "text-orientation",
      "text-rendering",
      "text-shadow",
      "text-size-adjust",
      "text-spacing-trim",
      "text-transform",
      "text-underline-offset",
      "text-underline-position",
      "text-wrap",
      "text-wrap-mode",
      "text-wrap-style",
      "user-select",
      "visibility",
      "white-space",
      "white-space-collapse",
      "widows",
      "word-break",
      "word-spacing",
      "word-wrap",
      "writing-mode",
      "-webkit-border-horizontal-spacing",
      "-webkit-border-vertical-spacing",
      "-webkit-font-smoothing",
      "-webkit-line-break",
      "-webkit-locale",
      "-webkit-print-color-adjust",
      "-webkit-tap-highlight-color",
      "-webkit-text-combine",
      "-webkit-text-fill-color",
      "-webkit-text-orientation",
      "-webkit-text-security",
      "-webkit-text-stroke",
      "-webkit-text-stroke-color",
      "-webkit-text-stroke-width",
      "-webkit-user-modify",
      "-webkit-writing-mode"};
  return kNames.contains(name) || name == "font" || name.starts_with("font-") ||
         name.starts_with("list-style") || name.starts_with("--");
}

// Who makes a declaration, the weakest first.
enum class Origin {
  kBrowser,     // Its own rules.
  kUser,        // Those that were put into every page.
  kAttributes,  // Like "width" of a picture.
  kPage,
  kElement,  // Its "style".
};

// Where a rule comes from.
struct Source {
  Origin origin = Origin::kPage;
  std::string selector;
  const StyleSheet* sheet = nullptr;  // Null if it has none, or is not known.
  int layer = 0;                      // Grows from the weakest one on.
};

// Of two declarations the one with the greater strength counts.
struct Strength {
  int origin = 0;
  int layer = 0;
  size_t order = 0;

  auto operator<=>(const Strength&) const = default;
};

// "!important" turns the order of the origins around, and that of the layers.
// But what an element has itself beats the rules of its page all the same.
Strength StrengthOf(const Source& source, bool is_important, size_t order) {
  // In the order of Origin. Attributes are never important.
  constexpr int kImportant[] = {9, 8, 5, 6, 7};
  const int origin = static_cast<int>(source.origin);
  return is_important ? Strength{kImportant[origin], -source.layer, order}
                      : Strength{origin, source.layer, order};
}

struct Declaration {
  std::string name;
  std::string value;
  // What it sets, if it is a shorthand and that is known: "margin-top" and so
  // on.
  std::vector<std::string> parts;
  std::string rule;
  std::string at;
  bool is_important = false;
  bool is_inherited = false;
  // Not told, but it keeps the element from inheriting something.
  bool is_browser = false;
};

// The line in the file, of a declaration.
std::string PlaceOf(const Source& source, const Json& property) {
  if (!source.sheet || source.sheet->url.empty()) {
    return "";
  }
  const Json& line = Inside(property, {"range", "startLine"});
  if (!line.is_number_integer()) {
    return source.sheet->url;
  }
  return source.sheet->url + ":" +
         std::to_string(int64_t{source.sheet->start_line} + AsInt(line) + 1);
}

// Gives |part|, whose value is only known when the page is drawn, to the
// shorthand with a "var()" that it is from.
void AddToShorthand(const std::string& part,
                    const std::vector<Declaration*>& shorthands) {
  Declaration* owner = shorthands.size() == 1 ? shorthands[0] : nullptr;
  for (Declaration* const shorthand : shorthands) {
    if (part.starts_with(shorthand->name + "-")) {
      owner = shorthand;
    }
  }
  if (owner) {
    owner->parts.push_back(part);
  }
}

// What |style| declares. After what the page has written, the browser lists all
// that comes of it, without a text. In its own rules and for attributes there
// is only that.
std::vector<std::shared_ptr<Declaration>> ReadDeclarations(
    const Json& style,
    const Source& source) {
  const bool has_texts =
      source.origin != Origin::kBrowser && source.origin != Origin::kAttributes;
  std::vector<std::shared_ptr<Declaration>> declarations;
  std::set<std::string> results;  // Those without a text.
  std::set<std::string> known;    // Of these, those of which it is clear why.
  for (const Json& property : ListOf(style, "cssProperties")) {
    const std::string name = TextOf(property, "name");
    if (name.empty() || FlagOf(property, "disabled") ||
        FlagOf(property, "implicit") ||
        (property.contains("parsedOk") && !FlagOf(property, "parsedOk"))) {
      continue;
    }
    if (has_texts && !property.contains("text")) {
      results.insert(name);
      continue;
    }
    auto declaration = std::make_shared<Declaration>();
    declaration->name = name;
    declaration->value = TextOf(property, "value");
    for (const Json& part : ListOf(property, "longhandProperties")) {
      declaration->parts.push_back(TextOf(part, "name"));
    }
    declaration->rule = source.selector;
    declaration->at = PlaceOf(source, property);
    declaration->is_important = FlagOf(property, "important");
    declaration->is_browser = source.origin == Origin::kBrowser;
    known.insert(name);
    known.insert(declaration->parts.begin(), declaration->parts.end());
    declarations.push_back(std::move(declaration));
  }
  std::vector<Declaration*> shorthands;
  for (const auto& declaration : declarations) {
    if (declaration->parts.empty() && !results.contains(declaration->name) &&
        !declaration->name.starts_with("--")) {
      shorthands.push_back(declaration.get());
    }
  }
  for (const std::string& result : results) {
    if (!known.contains(result)) {
      AddToShorthand(result, shorthands);
    }
  }
  return declarations;
}

// For each property the declaration that counts. That of a shorthand is there
// under the names of its parts as well.
class Cascade {
 public:
  void Add(const Json& style, const Source& source) {
    for (const auto& declaration : ReadDeclarations(style, source)) {
      const Strength strength =
          StrengthOf(source, declaration->is_important, ++order_);
      Put(declaration->name, declaration, strength);
      for (const std::string& part : declaration->parts) {
        Put(part, declaration, strength);
      }
    }
  }

  // Takes from |around| what nobody has set here.
  void Inherit(const Cascade& around) {
    for (const auto& [name, winner] : around.winners_) {
      if (IsInheritable(name) && winners_.try_emplace(name, winner).second) {
        winner.declaration->is_inherited = !winner.declaration->is_browser;
      }
    }
  }

  const Declaration* Find(const std::string& name) const {
    const auto found = winners_.find(name);
    return found == winners_.end() ? nullptr : found->second.declaration.get();
  }

  // The names that the page has written and that have an effect.
  std::vector<std::string> Names() const {
    std::vector<std::string> names;
    for (const auto& [name, winner] : winners_) {
      const Declaration& declaration = *winner.declaration;
      const bool counts =
          declaration.parts.empty() ||
          std::any_of(declaration.parts.begin(), declaration.parts.end(),
                      [&](const std::string& part) {
                        return Find(part) == &declaration;
                      });
      // Variables show in the values of the others.
      if (declaration.name == name && counts && !declaration.is_browser &&
          !name.starts_with("--")) {
        names.push_back(name);
      }
    }
    return names;
  }

 private:
  struct Winner {
    std::shared_ptr<Declaration> declaration;
    Strength strength;
  };

  void Put(const std::string& name,
           const std::shared_ptr<Declaration>& declaration,
           const Strength& strength) {
    Winner& winner = winners_[name];
    if (!winner.declaration || winner.strength < strength) {
      winner = {declaration, strength};
    }
  }

  std::map<std::string, Winner> winners_;
  size_t order_ = 0;
};

std::string LayerOf(const Json& rule) {
  std::string name;
  for (const Json& layer : ListOf(rule, "layers")) {
    name += TextOf(layer, "text") + "\n";
  }
  return name;
}

// What is said about one element. |styles| has its "matchedCSSRules": the
// weakest layer first, and in each layer the weakest rule.
Cascade ReadCascade(const Json& styles, const StyleSheets& sheets) {
  Cascade cascade;
  cascade.Add(ObjectOf(styles, "attributesStyle"),
              {Origin::kAttributes, "attributes"});
  int layer = 0;
  std::string layer_name;
  for (const Json& match : ListOf(styles, "matchedCSSRules")) {
    const Json& rule = ObjectOf(match, "rule");
    const std::string origin = TextOf(rule, "origin");
    if (origin == "user-agent") {
      cascade.Add(ObjectOf(rule, "style"), {Origin::kBrowser, ""});
      continue;
    }
    if (std::string name = LayerOf(rule); name != layer_name) {
      ++layer;
      layer_name = std::move(name);
    }
    const auto sheet = sheets.find(TextOf(rule, "styleSheetId"));
    cascade.Add(ObjectOf(rule, "style"),
                {origin == "injected" ? Origin::kUser : Origin::kPage,
                 AsText(Inside(rule, {"selectorList", "text"})),
                 sheet == sheets.end() ? nullptr : &sheet->second, layer});
  }
  cascade.Add(ObjectOf(styles, "inlineStyle"), {Origin::kElement, "style"});
  return cascade;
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
  Cascade cascade = ReadCascade(matched, sheets);
  // The nearest one first.
  for (const Json& around : ListOf(matched, "inherited")) {
    cascade.Inherit(ReadCascade(around, sheets));
  }
  const auto values = ReadComputed(computed);
  std::vector<ElementStyle> styles;
  for (const std::string& name : wanted.empty() ? cascade.Names() : wanted) {
    ElementStyle style;
    style.name = name;
    if (const Declaration* const declaration = cascade.Find(name)) {
      style.rule = declaration->rule;
      style.at = declaration->at;
      style.is_inherited = declaration->is_inherited;
      style.value = declaration->value;
    }
    // A shorthand has only what was declared.
    if (const auto value = values.find(name); value != values.end()) {
      style.value = value->second;
    }
    styles.push_back(std::move(style));
  }
  return styles;
}

}  // namespace t1000
