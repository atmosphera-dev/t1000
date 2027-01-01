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

  void Same() {
    EndUnread();
    ++same_;
  }

  void Unread(size_t line) {
    EndSame();
    if (unread_++ == 0) {
      unread_from_ = line;
    }
  }

  void Tell(const char* mark, const PageLine& line) {
    EndSame();
    EndUnread();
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
    EndUnread();
    return std::move(text_);
  }

 private:
  void Gone(const PageLine& line) {
    EndSame();
    EndUnread();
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

  void EndUnread() {
    if (unread_ > 0) {
      text_ += "  ... " + CountLines(unread_) +
               " not read yet. Read with \"from\": " +
               std::to_string(unread_from_ + 1) + ".\n";
      unread_ = 0;
    }
  }

  std::set<std::string> there_;  // The references that the page has now.
  size_t same_ = 0;              // Lines that have not been told yet.
  size_t unread_ = 0;
  size_t unread_from_ = 0;
  std::string text_;
};

std::string UnreadNotes(const std::vector<bool>& known) {
  std::string notes;
  for (size_t first = 0; first < known.size();) {
    if (known[first]) {
      ++first;
      continue;
    }
    size_t end = first + 1;
    while (end < known.size() && !known[end]) {
      ++end;
    }
    notes += "  ... " + CountLines(end - first) +
             " not read yet. Read with \"from\": " + std::to_string(first + 1) +
             ".\n";
    first = end;
  }
  return notes;
}

}  // namespace

std::optional<std::string> DescribeChanges(const PageText& before,
                                           const PageText& now,
                                           const std::vector<bool>* known,
                                           std::vector<bool>* told) {
  std::map<std::string, int> numbers;
  const std::vector<int> old_numbers = Number(before.lines, numbers);
  const auto matches = Match(old_numbers, Number(now.lines, numbers));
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
    size_t first = old;
    while (first < end) {
      if (known && !(*known)[first]) {
        ++first;
        continue;
      }
      size_t last = first + 1;
      while (last < end && (!known || (*known)[last])) {
        ++last;
      }
      report.Gone(before.lines.begin() + std::ptrdiff_t(first),
                  before.lines.begin() + std::ptrdiff_t(last));
      first = last;
    }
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
      if (told) {
        (*told)[i] = true;
      }
      has_shortened |= line.is_shortened;
      continue;
    }
    tell_gone(match);
    ++old;
    if (!is_same(i)) {
      report.Tell("~ ", line);
      if (told) {
        (*told)[i] = true;
      }
      has_shortened |= line.is_shortened;
    } else if (is_around[i]) {
      report.Tell("  ", line);
      if (told) {
        (*told)[i] = true;
      }
    } else if (known && !(*known)[match]) {
      report.Unread(i);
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
                         bool full,
                         size_t from) {
  const auto found =
      std::find_if(seen_.begin(), seen_.end(),
                   [&](const Seen& seen) { return seen.caller == caller; });
  std::optional<Seen> before;
  if (found != seen_.end()) {
    before = std::move(*found);
    seen_.erase(found);
  }
  ToldPage told;
  told.number = ++last_number_;
  std::vector<bool> known(page->lines.size(), false);
  std::vector<bool> sent(page->lines.size(), false);
  size_t first = 0;
  std::string read_on;
  bool continuation = from > 0 && before && before->document == document;
  const PageStart start = ReadPart(*page, 0, max_characters, false);
  told.text = page->header;
  std::optional<size_t> cut_at = start.lines < page->lines.size()
                                     ? std::optional(max_characters)
                                     : std::nullopt;
  if (before && before->document == document && !full) {
    std::map<std::string, int> numbers;
    const auto old_numbers = Number(before->page->lines, numbers);
    const auto matches = Match(old_numbers, Number(page->lines, numbers));
    if (matches) {
      for (size_t i = 0; i < matches->size(); ++i) {
        const size_t old = (*matches)[i];
        known[i] = old != kNone && before->known[old] &&
                   before->page->lines[old] == page->lines[i];
      }
      if (continuation) {
        // The requested line belongs to the previous answer's snapshot. If it
        // went away, continue at the next surviving line, not at its old
        // offset.
        first = page->lines.size();
        for (size_t i = 0; i < matches->size(); ++i) {
          if ((*matches)[i] != kNone && (*matches)[i] >= from - 1) {
            first = i;
            break;
          }
        }
      }
    } else {
      continuation = false;  // No safe correspondence: explicitly restart.
    }
    if (matches && (continuation || !before->cut_at ||
                    max_characters <= *before->cut_at)) {
      const bool is_same = page->lines == before->page->lines;
      std::optional<std::string> changes;
      if (is_same) {
        if (!continuation) {
          changes =
              "No line has changed yet since you last read it. Read the "
              "page with \"full\" to get all of it.\n";
          *changes += UnreadNotes(known);
        }
      } else {
        changes = DescribeChanges(*before->page, *page, &before->known, &sent);
      }
      if (continuation && !is_same && !changes) {
        continuation = false;
        first = 0;
      }
      if (changes &&
          (continuation || is_same ||
           CountCharacters(*changes) < CountCharacters(start.text))) {
        told.text += *changes;
        told.is_changes = true;
        for (size_t i = 0; i < known.size(); ++i) {
          known[i] = known[i] || sent[i];
        }
        if (!continuation) {
          cut_at = before->cut_at;
        }
      } else if (!continuation) {
        known.assign(known.size(), false);
        sent.assign(sent.size(), false);
        told.text += "This is the whole page, not only what has changed.\n";
      }
    }
  }
  if (continuation || !told.is_changes) {
    if (from > 0 && !continuation) {
      told.text +=
          "Your previous reading cannot be continued. Read again from "
          "the top.\n";
    }
    const PageStart part = ReadPart(*page, first, max_characters,
                                    continuation && max_characters > 0);
    told.text += page->lines.empty() ? page->instead : part.text;
    for (size_t i = first; i < first + part.lines; ++i) {
      known[i] = sent[i] = true;
    }
    const size_t next = first + part.lines;
    read_on = ReadOn(*page, next);
    for (const size_t i : RemainingHeadings(*page, next)) {
      told.text += "  from " + std::to_string(i + 1) + ": " +
                   LineOf(page->lines[i]) + "\n";
      sent[i] =
          true;  // Outline references are usable; the body is still unread.
    }
    cut_at = next < page->lines.size() ? std::optional(max_characters)
                                       : std::nullopt;
  }
  while (told.known_lines < known.size() && known[told.known_lines]) {
    ++told.known_lines;
  }
  for (size_t i = 0; i < sent.size(); ++i) {
    if (sent[i]) {
      told.told_lines.push_back(i);
    }
  }
  const bool has_shortened = std::ranges::any_of(
      told.told_lines, [&](size_t i) { return page->lines[i].is_shortened; });
  told.text += NotesOn(0, page->below_depth, has_shortened, page->too_deep);
  told.read_on = std::move(read_on);
  seen_.push_back({caller, document, std::move(page), cut_at, told.number,
                   std::move(known)});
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
