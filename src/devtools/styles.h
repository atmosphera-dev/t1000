// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_STYLES_H_
#define T1000_DEVTOOLS_STYLES_H_

#include <map>
#include <string>
#include <vector>

#include "commands/json.h"

namespace t1000 {

// One property of an element.
struct ElementStyle {
  std::string name;
  std::string value;  // As it is now, like "rgb(255, 0, 0)".
  // What has set it: a selector, "style" for the element's own attribute, or
  // "" if nothing in the page has.
  std::string rule;
  std::string at;             // Where the rule is, like "http://a/shop.css:12".
  bool is_inherited = false;  // From an element around it.
};

// Where the page's style sheets come from, by the IDs of the tools.
struct StyleSheet {
  std::string url;
  int start_line = 0;  // Of a sheet inside a document. From 0.
};
using StyleSheets = std::map<std::string, StyleSheet>;

// The styles that the page has given an element, by name. |matched| is the
// answer to "CSS.getMatchedStylesForNode", |computed| the one to
// "CSS.getComputedStyleForNode". What the browser does by itself is left out,
// but not of the ones in |wanted|; if there are any, only those are told.
std::vector<ElementStyle> FindStyles(const Json& matched,
                                     const Json& computed,
                                     const StyleSheets& sheets,
                                     const std::vector<std::string>& wanted);

}  // namespace t1000

#endif  // T1000_DEVTOOLS_STYLES_H_
