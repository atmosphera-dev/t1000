// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/last_expression.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace t1000 {
namespace {

using Strings = std::vector<std::string>;

// The statements, with a "!" before those that need a closed head.
Strings Find(const std::string& script) {
  Strings found;
  for (const LastStatement& last : FindLastStatements(script)) {
    EXPECT_LE(last.head, last.start);
    found.push_back((last.needs_closed_head ? "!" : "") +
                    script.substr(last.start, last.end - last.start));
  }
  return found;
}

TEST(LastExpressionTest, BeginsAfterASemicolon) {
  EXPECT_EQ(Find("const a = 1; a + 1"), Strings{"a + 1"});
  EXPECT_EQ(Find("a;b;(c);\n // the end\n"), Strings{"(c)"});
  EXPECT_EQ(Find("shop.n = 5;"), Strings{"shop.n = 5"});
  EXPECT_EQ(FindLastStatements("a; /* b */ c")[0].head, 2u);
}

TEST(LastExpressionTest, BeginsOnANewLineUnlessThatGoesOn) {
  EXPECT_EQ(Find("const a = 1\na"), Strings{"a"});
  EXPECT_EQ(Find("list\n  .map(a)\n  .length"),
            Strings{"list\n  .map(a)\n  .length"});
  EXPECT_EQ(Find("const a = b\n(c)"), Strings{});
  EXPECT_EQ(Find("a\n++b"), (Strings{"++b", "a\n++b"}));
  EXPECT_EQ(Find("a\n!b"), (Strings{"!b", "a\n!b"}));
  EXPECT_EQ(Find("a\n!= b"), Strings{"a\n!= b"});
}

TEST(LastExpressionTest, BeginsAfterABlock) {
  EXPECT_EQ(Find("if (a) { b; }\nc"), Strings{"c"});
  EXPECT_EQ(Find("if (a) { b; } c"), Strings{"!c"});
  EXPECT_EQ(Find("for (;;) {}\n[1, 2].map(d)"), Strings{"![1, 2].map(d)"});
}

TEST(LastExpressionTest, LooksIntoNothing) {
  EXPECT_EQ(Find("const a = ';\\';'; a"), Strings{"a"});
  EXPECT_EQ(Find("x = `;${b({c: `}`})};\n`; a"), Strings{"a"});
  EXPECT_EQ(Find("x = /[/;'\"]\\/;/g; a / b / c"), Strings{"a / b / c"});
  EXPECT_EQ(Find("let n = 1; n++ / 2; 42"), Strings{"42"});
  EXPECT_EQ(Find("n-- / 2; 1 + /[/]/.length"), Strings{"1 + /[/]/.length"});
  EXPECT_EQ(Find("a; f(() => { b;\nc })"), Strings{"f(() => { b;\nc })"});
  EXPECT_EQ(Find("a; b /* ;\n*/ + c // ; d"), Strings{"b /* ;\n*/ + c"});
}

TEST(LastExpressionTest, KnowsWhatIsNoExpression) {
  for (const char* script :
       {"const a = 1", "a; function b() {}", "a; async function b() {}",
        "a; class B {}", "a; if (b) c", "a; for (const b of c) d", "a; {b}", "",
        " // a", ";"}) {
    EXPECT_EQ(Find(script), Strings{}) << script;
  }
  EXPECT_EQ(Find("a; async () => 1"), Strings{"async () => 1"});
}

TEST(LastExpressionTest, GivesUpOnWhatHasNoEnd) {
  for (const char* script :
       {"a; 'b", "a; `b", "a; `${b", "a; /b", "a; (b", "a; b)", "a; }b"}) {
    EXPECT_EQ(Find(script), Strings{}) << script;
  }
  std::string deep = "a; ";
  for (int i = 0; i < 100000; ++i) {
    deep += "`${";
  }
  EXPECT_EQ(Find(deep), Strings{});
}

}  // namespace
}  // namespace t1000
