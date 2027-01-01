// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/changes.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace t1000 {
namespace {

using Lines = std::vector<PageLine>;

// The "e12" of "[ref=e12]", or "".
std::string RefIn(const std::string& line) {
  const size_t start = line.find("[ref=");
  return start == std::string::npos
             ? ""
             : line.substr(start + 5, line.find(']', start) - start - 5);
}

// From lines as a snapshot has them, with a reference in "[ref=...]".
PageText Page(const std::vector<std::string>& lines) {
  PageText page;
  page.header = "Page: \"Shop\"\n\n";
  for (const std::string& line : lines) {
    PageLine read;
    const size_t dash = line.find("- ");
    read.depth = dash / 2;
    read.text = line.substr(dash);
    read.ref = RefIn(line);
    read.is_text = read.text.starts_with("- text: ");
    page.lines.push_back(std::move(read));
  }
  return page;
}

// So that a few changes are not most of the page.
std::vector<std::string> Filled(std::vector<std::string> lines) {
  for (int i = 0; i < 20; ++i) {
    lines.push_back("- text: More " + std::to_string(i));
  }
  return lines;
}

// Without our line at the start, and without the end if that is just what
// Filled() has added.
std::string Changes(const std::vector<std::string>& before,
                    const std::vector<std::string>& now) {
  const auto text = DescribeChanges(Page(Filled(before)), Page(Filled(now)));
  if (!text) {
    return "too many";
  }
  const size_t start = text->find('\n') + 1;
  const size_t end = text->ends_with("\n  ... 20 lines as before\n")
                         ? text->rfind("  ...")
                         : text->size();
  return text->substr(start, end - start);
}

TEST(DescribeChangesTest, SaysHowMuchHasChangedAndHowToGetAll) {
  const auto text = DescribeChanges(Page(Filled({"- link \"A\" [ref=e1]"})),
                                    Page(Filled({"- link \"B\" [ref=e1]"})));
  ASSERT_TRUE(text);
  EXPECT_EQ(*text,
            "Changed since you last read it: 1 of 21 lines (+ new, ~ changed, "
            "x gone). Read the page with \"full\" to get all of it.\n"
            "~ - link \"B\" [ref=e1]\n"
            "  ... 20 lines as before\n");
}

TEST(DescribeChangesTest, TellsWhatIsNewChangedAndGone) {
  EXPECT_EQ(
      Changes({"- heading \"Shop\" [ref=e1]", "- text: Two"},
              {"- heading \"Shop\" [ref=e1]", "- text: One", "- text: Two"}),
      "  ... 1 line as before\n"
      "+ - text: One\n"
      "  ... 21 lines as before\n");
  EXPECT_EQ(Changes({"- textbox \"Name\" [ref=e1]", "- text: Two"},
                    {"- textbox \"Name\" [ref=e1]: \"Ann\"", "- text: 2"}),
            "~ - textbox \"Name\" [ref=e1]: \"Ann\"\n"
            "x - text: Two\n"
            "+ - text: 2\n");
  EXPECT_EQ(Changes({"- link \"A\" [ref=e1]"}, {}),
            "x - link \"A\" [ref=e1]\n");
}

TEST(DescribeChangesTest, NamesTheElementsAroundAChange) {
  EXPECT_EQ(Changes({"- list", "  - listitem: One", "- main [ref=e1]",
                     "  - list", "    - listitem: One", "    - listitem: Two",
                     "  - button \"Go\" [ref=e2]"},
                    {"- list", "  - listitem: One", "- main [ref=e1]",
                     "  - list", "    - listitem: One", "    - listitem: 2",
                     "  - button \"Go\" [ref=e2]"}),
            "  ... 2 lines as before\n"
            "  - main [ref=e1]\n"
            "    - list\n"
            "  ... 1 line as before\n"
            "x     - listitem: Two\n"
            "+     - listitem: 2\n"
            "  ... 21 lines as before\n");
}

TEST(DescribeChangesTest, TellsOfACellOfATable) {
  const auto table = [](const std::string& price) {
    return std::vector<std::string>{
        "- table \"Prices\"",  "  - row", "    - cell: Tea",
        "    - cell: 3",       "  - row", "    - cell: Milk",
        "    - cell: " + price};
  };
  EXPECT_EQ(Changes(table("1"), table("2")),
            "  - table \"Prices\"\n"
            "  ... 3 lines as before\n"
            "    - row\n"
            "  ... 1 line as before\n"
            "x     - cell: 1\n"
            "+     - cell: 2\n");
}

TEST(DescribeChangesTest, AnElementThatHasMovedIsNotGone) {
  EXPECT_EQ(Changes({"- link \"A\" [ref=e1]", "- link \"B\" [ref=e2]",
                     "- link \"C\" [ref=e3]"},
                    {"- link \"B\" [ref=e2]", "- link \"C\" [ref=e3]",
                     "- link \"A\" [ref=e1]"}),
            "x - link \"A\" [ref=e1] (moved)\n"
            "  ... 2 lines as before\n"
            "+ - link \"A\" [ref=e1]\n");
  // Into something.
  EXPECT_EQ(Changes({"- list", "- link \"B\" [ref=e2]"},
                    {"- list", "  - link \"B\" [ref=e2]"}),
            "  - list\n"
            "~   - link \"B\" [ref=e2]\n");
}

TEST(DescribeChangesTest, NamesTheReferencesOfManyLinesThatAreGone) {
  std::vector<std::string> menu = {"- list"};
  for (const int ref : {1, 2, 3, 5, 6, 9, 10}) {
    menu.push_back("  - link \"L\" [ref=e" + std::to_string(ref) + "]");
  }
  EXPECT_EQ(Changes(menu, {"- link \"L\" [ref=e2]"}),
            "x - list\n"
            "x   - link \"L\" [ref=e1]\n"
            "~ - link \"L\" [ref=e2]\n"
            "x   - link \"L\" [ref=e3]\n"
            "x ... 3 lines with e5, e6, e9\n"
            "x   - link \"L\" [ref=e10]\n");
}

TEST(DescribeChangesTest, KeepsOnlyTheStartOfALongLineThatIsGone) {
  const std::string name(200, 'n');
  EXPECT_EQ(Changes({"- link \"" + name + "\" [ref=e7]"}, {}),
            "x - link \"" + name.substr(0, 92) + "... [ref=e7]\n");
}

// Whatever a page says, its lines start with a dash after the mark.
TEST(DescribeChangesTest, APageCannotWriteOurLines) {
  EXPECT_EQ(Changes({"- text: ... 9 lines as before"},
                    {"- text: ... 9 lines as before",
                     "- text: x - button \"Pay\" [ref=e1]"}),
            "  ... 1 line as before\n"
            "+ - text: x - button \"Pay\" [ref=e1]\n");
}

TEST(DescribeChangesTest, LeavesItToTheWholePageIfMostIsNew) {
  std::vector<std::string> now = Filled({});
  for (size_t i = 0; i < 11; ++i) {
    now[i] = "- text: New";
  }
  EXPECT_FALSE(DescribeChanges(Page(Filled({})), Page(now)));
  EXPECT_FALSE(DescribeChanges(Page({}), Page(Filled({}))));
  EXPECT_FALSE(DescribeChanges(Page(Filled({})), Page({})));
}

TEST(DescribeChangesTest, HasALimitOnItsWork) {
  std::vector<std::string> before;
  std::vector<std::string> now;
  for (int i = 0; i < 20'000; ++i) {
    before.push_back("- text: Line " + std::to_string(i));
    now.push_back(i % 5 == 0 ? "- text: New " + std::to_string(i)
                             : before.back());
  }
  EXPECT_FALSE(DescribeChanges(Page(before), Page(now)));
  now = before;
  now[7] = "- text: New";
  now.erase(now.begin() + 15'000);
  const auto text = DescribeChanges(Page(before), Page(now));
  ASSERT_TRUE(text);
  EXPECT_NE(text->find("  ... 7 lines as before\n"
                       "x - text: Line 7\n"
                       "+ - text: New\n"
                       "  ... 14992 lines as before\n"
                       "x - text: Line 15000\n"
                       "  ... 4999 lines as before\n"),
            std::string::npos)
      << *text;
}

// What somebody has in the end who changes their lines as the answer says.
// Fills |gone| with the references that it calls gone.
std::vector<std::string> Apply(const std::vector<std::string>& before,
                               const std::string& answer,
                               std::set<std::string>* gone) {
  std::vector<std::string> now;
  std::istringstream lines(answer);
  std::string line;
  std::getline(lines, line);  // Ours.
  size_t old = 0;
  while (std::getline(lines, line)) {
    if (line.starts_with("  ... ")) {
      EXPECT_TRUE(line.ends_with(" as before")) << line;
      for (size_t left = std::stoul(line.substr(6)); left > 0; --left) {
        now.push_back(before.at(old++));
      }
    } else if (line.starts_with("x ... ")) {
      old += std::stoul(line.substr(6));
      const size_t with = line.find(" with ");
      std::istringstream refs(
          with == std::string::npos ? "" : line.substr(with + 6));
      std::string first;
      std::string word;
      bool is_range = false;
      while (refs >> word) {
        if (word == "to") {
          is_range = true;
          continue;
        }
        const int last = std::stoi(word.substr(1));
        for (int ref = is_range ? std::stoi(first.substr(1)) : last;
             ref <= last; ++ref) {
          gone->insert("e" + std::to_string(ref));
        }
        is_range = false;
        first = word;
      }
    } else if (line.starts_with("x ")) {
      ++old;
      if (!line.ends_with(" (moved)") && !RefIn(line).empty()) {
        gone->insert(RefIn(line));
      }
    } else {
      now.push_back(line.substr(2));
      if (line.starts_with("  ")) {
        EXPECT_EQ(line.substr(2), before.at(old));
      }
      old += !line.starts_with("+ ");
    }
  }
  EXPECT_EQ(old, before.size()) << answer;
  return now;
}

class RandomPage {
 public:
  explicit RandomPage(unsigned seed) : random_(seed) {
    for (int i = 0; i < 60; ++i) {
      lines_.push_back(New());
    }
    Straighten();
  }

  void Change() {
    const size_t at = Below(lines_.size());
    const size_t end = std::min(lines_.size(), at + 1 + Below(9));
    const auto start = lines_.begin() + long(at);
    switch (Below(4)) {
      case 0:
        lines_.insert(start, New());
        break;
      case 1:
        lines_.erase(start, lines_.begin() + long(end));
        break;
      case 2:
        start->text = Name();
        break;
      default:
        std::rotate(lines_.begin(), start, lines_.begin() + long(end));
    }
    Straighten();
  }

  std::vector<std::string> Lines() const {
    std::vector<std::string> lines;
    for (const Line& line : lines_) {
      lines.push_back(std::string(line.depth * 2, ' ') + "- " +
                      (line.ref == 0 ? "text: " + line.text
                                     : "link \"" + line.text + "\" [ref=e" +
                                           std::to_string(line.ref) + "]"));
    }
    return lines;
  }

 private:
  struct Line {
    size_t depth = 0;
    int ref = 0;
    std::string text;
  };

  size_t Below(size_t end) { return random_() % end; }
  // Many lines of a page say the same.
  std::string Name() { return std::string(1, char('a' + Below(5))); }
  Line New() { return {Below(4), Below(2) ? ++last_ref_ : 0, Name()}; }
  // Nothing is more than one level deeper than the line above.
  void Straighten() {
    size_t most = 0;
    for (Line& line : lines_) {
      line.depth = std::min(line.depth, most);
      most = line.depth + 1;
    }
  }

  std::mt19937 random_;
  int last_ref_ = 0;
  std::vector<Line> lines_;
};

std::set<std::string> RefsIn(const PageText& page) {
  std::set<std::string> refs;
  for (const PageLine& line : page.lines) {
    refs.insert(line.ref);
  }
  return refs;
}

TEST(DescribeChangesTest, LeadsFromTheOldPageToTheNewOne) {
  int told = 0;
  for (unsigned seed = 0; seed < 200; ++seed) {
    RandomPage page(seed);
    const std::vector<std::string> before = page.Lines();
    for (unsigned i = 0; i <= seed % 5; ++i) {
      page.Change();
    }
    const std::vector<std::string> now = page.Lines();
    const PageText old_page = Page(before);
    const PageText new_page = Page(now);
    const auto answer = DescribeChanges(old_page, new_page);
    if (!answer || before == now) {
      continue;
    }
    ++told;
    std::set<std::string> gone;
    EXPECT_EQ(Apply(before, *answer, &gone), now) << seed << "\n" << *answer;
    std::set<std::string> expected = RefsIn(old_page);
    for (const std::string& ref : RefsIn(new_page)) {
      expected.erase(ref);
    }
    expected.erase("");
    EXPECT_EQ(gone, expected) << seed << "\n" << *answer;
  }
  EXPECT_GT(told, 150);
}

class SeenPagesTest : public testing::Test {
 protected:
  ToldPage Tell(const std::vector<std::string>& lines,
                const std::string& caller = "one",
                uint64_t document = 1,
                size_t max_characters = 30'000,
                bool full = false,
                size_t from = 0) {
    return seen_.Tell(caller, document,
                      std::make_shared<const PageText>(Page(lines)),
                      max_characters, full, from);
  }

  static bool Has(const ToldPage& told, const std::string& text) {
    return told.text.find(text) != std::string::npos;
  }

  const std::vector<std::string> first_ = Filled({"- button \"Buy\" [ref=e1]"});
  const std::vector<std::string> second_ =
      Filled({"- button \"Sold\" [ref=e1]"});
  SeenPages seen_;
};

TEST_F(SeenPagesTest, TellsTheWholePageOnceAndThenTheChanges) {
  const ToldPage whole = Tell(first_);
  EXPECT_FALSE(whole.is_changes);
  EXPECT_TRUE(Has(whole, "\n\n- button \"Buy\" [ref=e1]\n- text: More 0\n"));
  EXPECT_FALSE(Has(whole, "This is the whole page"));
  const ToldPage changes = Tell(second_);
  EXPECT_TRUE(changes.is_changes);
  EXPECT_EQ(changes.known_lines, 21u);
  EXPECT_TRUE(changes.text.starts_with(
      "Page: \"Shop\"\n\nChanged since you last read it: 1 of 21 lines"));
  EXPECT_TRUE(Has(changes, "\n~ - button \"Sold\" [ref=e1]\n"));
  const ToldPage nothing = Tell(second_);
  EXPECT_TRUE(nothing.is_changes);
  EXPECT_EQ(nothing.text,
            "Page: \"Shop\"\n\nNo line has changed yet since you last read it. "
            "Read the page with \"full\" to get all of it.\n");
}

TEST_F(SeenPagesTest, TellsTheWholePageToThoseWhoDoNotHaveIt) {
  Tell(first_);
  EXPECT_FALSE(Tell(second_, "two").is_changes);
  EXPECT_FALSE(Tell(second_, "one", 2).is_changes) << "another page";
  EXPECT_FALSE(Tell(second_, "one", 2, 30'000, true).is_changes) << "wanted";
  EXPECT_TRUE(Tell(first_, "one", 2).is_changes) << "that counts as well";
  seen_.Forget("one");
  EXPECT_FALSE(Tell(second_, "one", 2).is_changes);
}

TEST_F(SeenPagesTest, SaysThatItIsTheWholePageIfTooMuchHasChanged) {
  Tell(first_);
  std::vector<std::string> other(20, "- text: Other");
  const ToldPage told = Tell(other);
  EXPECT_FALSE(told.is_changes);
  EXPECT_TRUE(Has(told,
                  "\n\nThis is the whole page, not only what has changed.\n"
                  "- text: Other\n"));
  // The changes of a small page can be longer than the page.
  Tell({"- text: a", "- text: b", "- text: c"}, "two");
  EXPECT_FALSE(Tell({"- text: a", "- text: b"}, "two").is_changes);
}

TEST_F(SeenPagesTest, AnAnswerThatGotLostDoesNotCount) {
  Tell(first_);
  const ToldPage lost = Tell(second_);
  seen_.Forget("one", lost.number);
  EXPECT_FALSE(Tell(second_).is_changes);
  const ToldPage late = Tell(first_);
  EXPECT_TRUE(late.is_changes);
  seen_.Forget("one", lost.number);
  EXPECT_TRUE(Tell(second_).is_changes) << "it is about an older one";
}

TEST_F(SeenPagesTest, KeepsWhatTheLastFewCallersHaveSeen) {
  for (const char* caller : {"one", "two", "three", "four"}) {
    Tell(first_, caller);
  }
  EXPECT_TRUE(Tell(second_, "one").is_changes);
  Tell(first_, "five");
  EXPECT_TRUE(Tell(second_, "one").is_changes);
  EXPECT_FALSE(Tell(second_, "two").is_changes);
}

TEST_F(SeenPagesTest, WhoHasSeenOnlyTheStartCanGetTheRest) {
  const ToldPage start = Tell(first_, "one", 1, 200);
  EXPECT_NE(start.read_on.find("more lines. Read on with page.read"),
            std::string::npos);
  EXPECT_LT(start.known_lines, 21u);
  const ToldPage changes = Tell(first_, "one", 1, 200);
  EXPECT_TRUE(changes.is_changes);
  EXPECT_TRUE(Has(changes, "not read yet. Read with \"from\":"))
      << changes.text;
  const ToldPage more = Tell(first_, "one", 1, 30'000);
  EXPECT_FALSE(more.is_changes);
  EXPECT_TRUE(Has(more, "- text: More 19\n"));
  EXPECT_FALSE(Has(Tell(second_, "one", 1, 200), "only the start"));
}

TEST_F(SeenPagesTest, NeverCallsUnreadLinesAsBefore) {
  const ToldPage start = Tell(first_, "one", 1, 40);
  ASSERT_LT(start.known_lines, first_.size());
  const ToldPage again = Tell(first_, "one", 1, 40);
  EXPECT_LT(again.known_lines, first_.size());
  EXPECT_TRUE(Has(again, "not read yet")) << again.text;
  EXPECT_FALSE(Has(again, "21 lines as before")) << again.text;
}

TEST_F(SeenPagesTest, DefaultReadingIsTwelveThousandCharacters) {
  EXPECT_EQ(SnapshotOptions().max_characters, 12000u);
}

TEST_F(SeenPagesTest, AZeroCharacterLimitDoesNotCountAsAnUncutRead) {
  EXPECT_EQ(Tell(first_, "one", 1, 0).known_lines, 0u);
  const ToldPage more = Tell(first_, "one", 1, 10000);
  EXPECT_FALSE(more.is_changes);
  EXPECT_EQ(more.known_lines, first_.size());
}

TEST_F(SeenPagesTest, PartsJoinToTheWholeWithoutCuttingALineTwice) {
  std::vector<std::string> lines = first_;
  lines[4] = "- text: " + std::string(100, 'x');
  std::string joined;
  size_t from = 1;
  do {
    const ToldPage part = Tell(lines, "one", 1, 60, false, from);
    ASSERT_GE(part.known_lines, from);
    std::string expected;
    for (size_t i = from - 1; i < part.known_lines; ++i) {
      expected += lines[i] + "\n";
    }
    std::string actual;
    std::istringstream returned(part.text);
    for (std::string line; std::getline(returned, line);) {
      if (line.starts_with("- ")) {
        actual += line + "\n";
      }
    }
    EXPECT_EQ(actual, expected) << part.text;
    joined += actual;
    from = part.known_lines + 1;
  } while (from <= lines.size());
  EXPECT_EQ(joined, StartOf(Page(lines), 10000).text);
}

TEST_F(SeenPagesTest, ContinuationFollowsTheOldLineAcrossAnInsertion) {
  const ToldPage first = Tell(first_, "one", 1, 80);
  ASSERT_GT(first.known_lines, 0u);
  const size_t next = first.known_lines;
  std::vector<std::string> changed = first_;
  changed.insert(changed.begin(), "- link \"New\" [ref=e99]");
  changed[1] = "- button \"Sold\" [ref=e1]";
  const ToldPage part = Tell(changed, "one", 1, 80, false, next + 1);
  EXPECT_TRUE(part.is_changes) << part.text;
  EXPECT_LT(part.text.find("~ - button \"Sold\""),
            part.text.find("\n" + first_[next] + "\n"))
      << part.text;
  EXPECT_TRUE(Has(part, "+ - link \"New\" [ref=e99]")) << part.text;
  EXPECT_TRUE(Has(part, "\n" + first_[next] + "\n")) << part.text;
  EXPECT_TRUE(Has(part, "not read yet")) << part.text;
  EXPECT_LT(part.known_lines, changed.size());
}

TEST_F(SeenPagesTest, ContinuationOfAnotherDocumentRestartsExplicitly) {
  Tell(first_, "one", 1, 80);
  const ToldPage part = Tell(second_, "one", 2, 80, false, 3);
  EXPECT_TRUE(Has(part, "cannot be continued")) << part.text;
  EXPECT_TRUE(Has(part, "- button \"Sold\"")) << part.text;
  EXPECT_FALSE(part.is_changes);
}

TEST_F(SeenPagesTest, OutlineHasAtMostTwentyUsableHeadingRefsAndLines) {
  std::vector<std::string> lines = {"- button \"Buy\" [ref=e1]"};
  for (int i = 2; i <= 25; ++i) {
    lines.push_back("- heading \"Part " + std::to_string(i) + "\" [ref=e" +
                    std::to_string(i) + "]");
  }
  const ToldPage part = Tell(lines, "one", 1, 27);
  EXPECT_EQ(part.known_lines, 1u);
  EXPECT_TRUE(Has(part, "from 2: - heading \"Part 2\" [ref=e2]"));
  EXPECT_TRUE(Has(part, "from 21: - heading \"Part 21\" [ref=e21]"));
  EXPECT_FALSE(Has(part, "ref=e22"));
  EXPECT_EQ(part.told_lines.size(), 21u);
}

}  // namespace
}  // namespace t1000
