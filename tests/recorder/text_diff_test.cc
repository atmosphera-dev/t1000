// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "text_diff.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace t1000::recorder {
namespace {

using Lines = std::vector<std::string>;

// One line for each letter.
Lines Letters(const std::string& text) {
  Lines lines;
  for (const char letter : text) {
    lines.emplace_back(1, letter);
  }
  return lines;
}

std::string Diff(const std::string& before, const std::string& after) {
  std::string text;
  for (const std::string& line : DiffLines(Letters(before), Letters(after))) {
    text += line;
  }
  return text;
}

// All that can be left of |text| without the letters of |part|, which are in it
// in this order.
std::set<std::string> RemoveInOrder(const std::string& text,
                                    const std::string& part) {
  std::set<std::string> left;
  for (unsigned removed = 0; removed < 1U << text.size(); ++removed) {
    std::string out;
    std::string rest;
    for (size_t i = 0; i < text.size(); ++i) {
      (removed >> i & 1 ? out : rest) += text[i];
    }
    if (out == part) {
      left.insert(rest);
    }
  }
  return left;
}

TEST(RecorderTextDiffTest, FindsWhatWentAndCame) {
  EXPECT_EQ(Diff("", ""), "");
  EXPECT_EQ(Diff("abc", "abc"), "");
  EXPECT_EQ(Diff("", "ab"), "+a+b");
  EXPECT_EQ(Diff("ab", ""), "-a-b");
  EXPECT_EQ(Diff("abcde", "abXde"), "-c+X");
  EXPECT_EQ(Diff("abcde", "Xabde"), "+X-c");
  EXPECT_EQ(Diff("abc", "xyz"), "-a-b-c+x+y+z");
}

TEST(RecorderTextDiffTest, KeepsTogetherWhatStaysInOrder) {
  // "a" moved; the longest part in order stays.
  EXPECT_EQ(Diff("abcd", "bcda"), "-a+a");
  EXPECT_EQ(Diff("1a2b3c4", "5a6b7c8"), "-1+5-2+6-3+7-4+8");
}

TEST(RecorderTextDiffTest, FindsChangesAmongEqualLines) {
  EXPECT_EQ(Diff("--a--b--", "--a--c--"), "-b+c");
  EXPECT_EQ(Diff("a----b", "a---b"), "--");
  EXPECT_EQ(Diff("----", "--"), "----");
}

TEST(RecorderTextDiffTest, TurnsOneTextIntoTheOther) {
  // Every text of up to 5 letters out of 3, compared with some others.
  Lines texts = {""};
  for (size_t i = 0; i < texts.size() && texts[i].size() < 5; ++i) {
    for (const char letter : {'a', 'b', 'c'}) {
      texts.push_back(texts[i] + letter);
    }
  }
  for (size_t i = 0; i < texts.size(); ++i) {
    const std::string& before = texts[i];
    const std::string& after = texts[(i * 7 + 13) % texts.size()];
    const std::string diff = Diff(before, after);
    std::string gone;
    std::string came;
    for (size_t j = 0; j + 1 < diff.size(); j += 2) {
      (diff[j] == '-' ? gone : came) += diff[j + 1];
    }
    // What stays can be the same on both sides, in the same order.
    const std::set<std::string> left = RemoveInOrder(before, gone);
    const std::set<std::string> right = RemoveInOrder(after, came);
    ASSERT_TRUE(std::any_of(
        left.begin(), left.end(),
        [&right](const std::string& text) { return right.contains(text); }))
        << before << " " << after << " " << diff;
  }
}

TEST(RecorderTextDiffTest, CopesWithLongTexts) {
  Lines before;
  Lines after;
  for (int i = 0; i < 100'000; ++i) {
    before.push_back("line " + std::to_string(i));
    after.push_back((i % 1000 == 0 ? "new " : "line ") + std::to_string(i));
  }
  EXPECT_EQ(DiffLines(before, after).size(), 200U);
}

TEST(RecorderTextDiffTest, MakesLinesOfAnyValue) {
  EXPECT_EQ(ToLines("one"), (Lines{"one"}));
  EXPECT_EQ(ToLines("one\n\ntwo\n"), (Lines{"one", "", "two"}));
  EXPECT_EQ(ToLines(Json()), (Lines{"null"}));
  EXPECT_EQ(ToLines({{"text", "- link\n- button"},
                     {"tab", {{"id", "t-1"}, {"sizes", {1, 2}}}},
                     {"empty", Json::object()}}),
            (Lines{"empty: {}", "tab.id: t-1", "tab.sizes.0: 1",
                   "tab.sizes.1: 2", "- link", "- button"}));
}

}  // namespace
}  // namespace t1000::recorder
