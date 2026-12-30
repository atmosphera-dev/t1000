// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/changes.h"

#include <algorithm>
#include <map>
#include <set>
#include <string_view>
#include <utility>

#include "page/text.h"

namespace t1000 {
namespace {

using Lines = std::vector<PageLine>;

constexpr size_t kNone = static_cast<size_t>(-1);

// Pages that differ in more lines are not worth the work: so many changes would
// be longer than what a reading tells at most.
constexpr int kMostDifferences = 1000;

// So many lines in a row that are gone are told one by one.
constexpr size_t kMostGoneLines = 4;
// Of the text of a line that is gone.
constexpr size_t kLongGone = 100;

// Equal numbers for lines that are the same one: by its reference, or, without
// one, if nothing about it is different.
std::vector<int> Number(const Lines& lines, std::map<std::string, int>& known) {
  std::vector<int> numbers;
  numbers.reserve(lines.size());
  for (const PageLine& line : lines) {
    const std::string key = line.ref.empty() ? LineOf(line) : line.ref;
    numbers.push_back(
        known.emplace(key, static_cast<int>(known.size())).first->second);
  }
  return numbers;
}

// For each number in |now| the place of the same one in |before|, or kNone: a
// longest common part, as Myers finds it. Nothing if it would take too long.
std::optional<std::vector<size_t>> Match(const std::vector<int>& before,
                                         const std::vector<int>& now) {
  std::vector<size_t> matches(now.size(), kNone);
  size_t start = 0;
  size_t before_end = before.size();
  size_t now_end = now.size();
  while (start < before_end && start < now_end && before[start] == now[start]) {
    matches[start] = start;
    ++start;
  }
  while (before_end > start && now_end > start &&
         before[before_end - 1] == now[now_end - 1]) {
    matches[--now_end] = --before_end;
  }
  const int height = static_cast<int>(before_end - start);
  const int width = static_cast<int>(now_end - start);
  const int most = std::min(height + width, kMostDifferences);
  // How far down one gets on each diagonal (down minus right), from
  // -differences to +differences; for each number of differences.
  std::vector<std::vector<int>> reached;
  const auto enter = [&reached](int differences, int diagonal) {
    const std::vector<int>& last = reached[size_t(differences) - 1];
    const auto at = [&](int other) {
      const int index = other + differences - 1;
      return index < 0 || index >= int(last.size()) ? -1 : last[size_t(index)];
    };
    // From the diagonal above by one line that is gone, or from the one below
    // by one that is new.
    const int gone = at(diagonal - 1);
    const int added = at(diagonal + 1);
    return diagonal == -differences || (diagonal != differences && gone < added)
               ? std::pair(added, false)
               : std::pair(gone + 1, true);
  };
  for (int differences = 0; differences <= most; ++differences) {
    std::vector<int> far(size_t(2 * differences + 1), -1);
    for (int diagonal = -differences; diagonal <= differences; diagonal += 2) {
      int down = differences == 0 ? 0 : enter(differences, diagonal).first;
      while (down < height && down - diagonal < width && down >= 0 &&
             down - diagonal >= 0 &&
             before[start + size_t(down)] ==
                 now[start + size_t(down - diagonal)]) {
        ++down;
      }
      far[size_t(diagonal + differences)] = down;
    }
    reached.push_back(std::move(far));
    const int last = height - width;
    if (std::abs(last) > differences || (last + differences) % 2 != 0 ||
        reached.back()[size_t(last + differences)] < height) {
      continue;
    }
    // The way back.
    int down = height;
    int diagonal = last;
    for (int left = differences; left >= 0; --left) {
      const auto [entered, was_gone] =
          left == 0 ? std::pair(0, false) : enter(left, diagonal);
      while (down > entered) {
        --down;
        matches[start + size_t(down - diagonal)] = start + size_t(down);
      }
      if (left > 0) {
        down = was_gone ? entered - 1 : entered;
        diagonal += was_gone ? -1 : 1;
      }
    }
    return matches;
  }
  return std::nullopt;
}

// Of each line: the one it is in, or kNone.
std::vector<size_t> FindParents(const Lines& lines) {
  std::vector<size_t> parents;
  parents.reserve(lines.size());
  std::vector<size_t> open;
  for (size_t i = 0; i < lines.size(); ++i) {
    while (!open.empty() && lines[open.back()].depth >= lines[i].depth) {
      open.pop_back();
    }
    parents.push_back(open.empty() ? kNone : open.back());
    open.push_back(i);
  }
  return parents;
}

uint64_t NumberOf(const std::string& ref) {
  return std::stoull(ref.substr(1));
}

// Like "e8 to e18, e20".
std::string ListRefs(const std::set<uint64_t>& numbers) {
  std::string list;
  for (auto first = numbers.begin(); first != numbers.end();) {
    auto last = first;
    auto next = std::next(first);
    while (next != numbers.end() && *next == *last + 1) {
      last = next++;
    }
    list += (list.empty() ? "e" : ", e") + std::to_string(*first);
    if (last != first) {
      list += (*last == *first + 1 ? ", e" : " to e") + std::to_string(*last);
    }
    first = next;
  }
  return list;
}

std::string CountLines(size_t count) {
  return std::to_string(count) + (count == 1 ? " line" : " lines");
}

// Writes down what became of the lines, one after the other.
class Report {
 public:
  explicit Report(const Lines& now) {
    for (const PageLine& line : now) {
      if (!line.ref.empty()) {
        there_.insert(line.ref);
      }
    }
  }

  void Same() { ++same_; }

  void Tell(const char* mark, const PageLine& line) {
    EndSame();
    text_ += mark + LineOf(line) + "\n";
  }

  // From |first| up to |last|, without that.
  void Gone(Lines::const_iterator first, Lines::const_iterator last) {
    const size_t count = size_t(last - first);
    if (count > 0 && count <= kMostGoneLines) {
      std::for_each(first, last, [this](const PageLine& line) { Gone(line); });
    } else if (count > 0) {
      Gone(*first);
      std::set<uint64_t> refs;
      for (auto line = first + 1; line != last - 1; ++line) {
        if (!line->ref.empty() && !there_.contains(line->ref)) {
          refs.insert(NumberOf(line->ref));
        }
      }
      text_ += "x ... " + CountLines(count - 2) +
               (refs.empty() ? "" : " with " + ListRefs(refs)) + "\n";
      Gone(*(last - 1));
    }
  }

  std::string Finish() && {
    EndSame();
    return std::move(text_);
  }

 private:
  void Gone(const PageLine& line) {
    EndSame();
    const std::string_view start = FirstCharacters(line.text, kLongGone);
    text_ += "x " + std::string(line.depth * 2, ' ') + std::string(start);
    const std::string ref = "[ref=" + line.ref + "]";
    if (start.size() < line.text.size()) {
      text_ += "...";
      if (!line.ref.empty() && start.find(ref) == std::string_view::npos) {
        text_ += " " + ref;
      }
    }
    // It is somewhere else, with a mark of its own.
    text_ += there_.contains(line.ref) ? " (moved)\n" : "\n";
  }

  void EndSame() {
    if (same_ > 0) {
      text_ += "  ... " + CountLines(same_) + " as before\n";
      same_ = 0;
    }
  }

  std::set<std::string> there_;  // The references that the page has now.
  size_t same_ = 0;              // Lines that have not been told yet.
  std::string text_;
};

}  // namespace

std::optional<std::string> DescribeChanges(const PageText& before,
                                           const PageText& now) {
  std::map<std::string, int> known;
  const std::vector<int> old_numbers = Number(before.lines, known);
  const auto matches = Match(old_numbers, Number(now.lines, known));
  if (!matches) {
    return std::nullopt;
  }
  const auto is_same = [&](size_t i) {
    const PageLine& old = before.lines[(*matches)[i]];
    return old.depth == now.lines[i].depth && old.text == now.lines[i].text;
  };
  std::vector<size_t> now_at(before.lines.size(), kNone);
  std::vector<bool> is_around(now.lines.size());
  const std::vector<size_t> parents = FindParents(now.lines);
  const std::vector<size_t> old_parents = FindParents(before.lines);
  size_t changes = 0;
  for (size_t i = 0; i < now.lines.size(); ++i) {
    const size_t old = (*matches)[i];
    if (old != kNone) {
      now_at[old] = i;
    }
    if (old == kNone || !is_same(i)) {
      ++changes;
      for (size_t in = parents[i]; in != kNone; in = parents[in]) {
        is_around[in] = true;
      }
    }
  }
  for (size_t i = 0; i < before.lines.size(); ++i) {
    if (now_at[i] == kNone) {
      ++changes;
      for (size_t in = old_parents[i]; in != kNone; in = old_parents[in]) {
        if (now_at[in] != kNone) {
          is_around[now_at[in]] = true;
        }
      }
    }
  }
  if (changes * 2 > now.lines.size()) {
    return std::nullopt;
  }
  Report report(now.lines);
  bool has_shortened = false;
  size_t old = 0;  // The first one not told yet.
  const auto tell_gone = [&](size_t end) {
    report.Gone(before.lines.begin() + std::ptrdiff_t(old),
                before.lines.begin() + std::ptrdiff_t(end));
    old = end;
  };
  for (size_t i = 0; i < now.lines.size(); ++i) {
    const PageLine& line = now.lines[i];
    const size_t match = (*matches)[i];
    if (match == kNone) {
      // First what was there in its place.
      size_t end = old;
      while (end < before.lines.size() && now_at[end] == kNone) {
        ++end;
      }
      tell_gone(end);
      report.Tell("+ ", line);
      has_shortened |= line.is_shortened;
      continue;
    }
    tell_gone(match);
    ++old;
    if (!is_same(i)) {
      report.Tell("~ ", line);
      has_shortened |= line.is_shortened;
    } else if (is_around[i]) {
      report.Tell("  ", line);
    } else {
      report.Same();
    }
  }
  tell_gone(before.lines.size());
  return "Changed since you last read it: " + std::to_string(changes) + " of " +
         CountLines(now.lines.size()) +
         " (+ new, ~ changed, x gone). Read the page with \"full\" to get all "
         "of it.\n" +
         std::move(report).Finish() +
         NotesOn(0, 0, has_shortened, now.too_deep);
}

ToldPage SeenPages::Tell(const std::string& caller,
                         uint64_t document,
                         std::shared_ptr<const PageText> page,
                         size_t max_characters,
                         bool full) {
  const auto found =
      std::find_if(seen_.begin(), seen_.end(),
                   [&](const Seen& seen) { return seen.caller == caller; });
  std::optional<Seen> before;
  if (found != seen_.end()) {
    before = std::move(*found);
    seen_.erase(found);
  }
  PageStart start = DescribeStart(*page, max_characters);
  ToldPage told{std::move(start.text), false, start.lines, ++last_number_};
  size_t cut_at = start.lines < page->lines.size() ? max_characters : 0;
  // Who wants more than the start they have seen gets it from the top.
  if (before && !full && before->document == document &&
      (before->cut_at == 0 || max_characters <= before->cut_at)) {
    const bool is_same = page->lines == before->page->lines;
    std::optional<std::string> changes =
        is_same
            ? "No line has changed yet since you last read it. Read the page "
              "with \"full\" to get all of it.\n"
            : DescribeChanges(*before->page, *page);
    if (changes) {
      *changes = page->header + *changes;
      if (before->cut_at > 0) {
        *changes +=
            "\nYou have seen only the start of this page. Read it with a "
            "larger \"characters\", or one element with its reference as "
            "\"ref\".\n";
      }
    }
    if (is_same ||
        (changes && CountCharacters(*changes) < CountCharacters(told.text))) {
      told.text = std::move(*changes);
      told.is_changes = true;
      told.known_lines = page->lines.size();
      cut_at = before->cut_at;
    } else {
      told.text.insert(page->header.size(),
                       "This is the whole page, not only what has changed.\n");
    }
  }
  seen_.push_back({caller, document, std::move(page), cut_at, told.number});
  if (seen_.size() > kMostCallers) {
    seen_.erase(seen_.begin());
  }
  return told;
}

void SeenPages::Forget(const std::string& caller, uint64_t number) {
  std::erase_if(seen_, [&](const Seen& seen) {
    return seen.caller == caller && (number == 0 || seen.number == number);
  });
}

}  // namespace t1000
