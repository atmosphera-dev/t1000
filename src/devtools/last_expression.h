// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_LAST_EXPRESSION_H_
#define T1000_DEVTOOLS_LAST_EXPRESSION_H_

#include <cstddef>
#include <string>
#include <vector>

namespace t1000 {

// Where the last statement of a script may begin.
struct LastStatement {
  size_t start = 0;
  size_t end = 0;   // Without the semicolon behind it.
  size_t head = 0;  // Where everything before it ends.
  // It is only one if what is before it needs no semicolon to end, as after
  // "if (a) { b }". Otherwise both would be one statement together.
  bool needs_closed_head = false;
};

// The places to try, the shortest first. This only looks at brackets, strings
// and the like, so only the browser can tell whether something is right: what
// is before it must be complete, and it must be an expression. The first place
// for which both are true is where it begins.
std::vector<LastStatement> FindLastStatements(const std::string& script);

}  // namespace t1000

#endif  // T1000_DEVTOOLS_LAST_EXPRESSION_H_
