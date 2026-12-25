// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "text_diff.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace t1000::recorder {
namespace {

void AddLines(const std::string& path,
              const Json& json,
              std::vector<std::string>& lines) {
  if (json.is_structured() && !json.empty()) {
    for (const auto& [key, value] : json.items()) {
      AddLines(path.empty() ? key : path + "." + key, value, lines);
    }
    return;
  }
  const std::string text =
      json.is_string() ? json.get<std::string>() : ToText(json);
  if (text.find('\n') == std::string::npos) {
    lines.push_back(path.empty() ? text : path + ": " + text);
    return;
  }
  size_t start = 0;
  while (start < text.size()) {
    const size_t end = std::min(text.find('\n', start), text.size());
    lines.push_back(text.substr(start, end - start));
    start = end + 1;
  }
}

// Lines [first, last) of a text.
struct Range {
  const std::vector<std::string>* lines;
  size_t first;
  size_t last;

  bool empty() const { return first == last; }
};

// Places where both texts have the same line.
using Pairs = std::vector<std::pair<size_t, size_t>>;

// Lines that are in both texts exactly once, in the order of the first text.
Pairs FindUniquePairs(const Range& before, const Range& after) {
  struct Places {
    int before = 0;
    int after = 0;
    size_t at = 0;  // In |after|.
  };
  std::unordered_map<std::string_view, Places> places;
  for (size_t i = before.first; i < before.last; ++i) {
    ++places[(*before.lines)[i]].before;
  }
  for (size_t i = after.first; i < after.last; ++i) {
    Places& place = places[(*after.lines)[i]];
    ++place.after;
    place.at = i;
  }
  Pairs pairs;
  for (size_t i = before.first; i < before.last; ++i) {
    const Places& place = places[(*before.lines)[i]];
    if (place.before == 1 && place.after == 1) {
      pairs.emplace_back(i, place.at);
    }
  }
  return pairs;
}

// As many of |pairs| as there can be with both sides going up.
Pairs KeepOrdered(const Pairs& pairs) {
  constexpr size_t kNone = static_cast<size_t>(-1);
  // For each length, the pair that ends such a row and is the first in |after|.
  std::vector<size_t> ends;
  std::vector<size_t> previous(pairs.size(), kNone);
  for (size_t i = 0; i < pairs.size(); ++i) {
    const auto end = std::lower_bound(
        ends.begin(), ends.end(), pairs[i].second,
        [&](size_t pair, size_t at) { return pairs[pair].second < at; });
    if (end != ends.begin()) {
      previous[i] = *std::prev(end);
    }
    if (end == ends.end()) {
      ends.push_back(i);
    } else {
      *end = i;
    }
  }
  Pairs ordered;
  for (size_t i = ends.empty() ? kNone : ends.back(); i != kNone;
       i = previous[i]) {
    ordered.push_back(pairs[i]);
  }
  std::reverse(ordered.begin(), ordered.end());
  return ordered;
}

void AddAll(char sign, const Range& range, std::vector<std::string>& diff) {
  for (size_t i = range.first; i < range.last; ++i) {
    diff.push_back(sign + (*range.lines)[i]);
  }
}

// This is "patience diff": lines that are in both texts once hold them
// together, and the same is done with what is between those. It takes little
// time also for long texts that have nothing in common.
void AddDiff(Range before, Range after, std::vector<std::string>& diff) {
  const auto same = [&](size_t a, size_t b) {
    return (*before.lines)[a] == (*after.lines)[b];
  };
  while (!before.empty() && !after.empty() && same(before.first, after.first)) {
    ++before.first;
    ++after.first;
  }
  while (!before.empty() && !after.empty() &&
         same(before.last - 1, after.last - 1)) {
    --before.last;
    --after.last;
  }
  const Pairs pairs = KeepOrdered(FindUniquePairs(before, after));
  if (pairs.empty()) {
    AddAll('-', before, diff);
    AddAll('+', after, diff);
    return;
  }
  for (const auto& [a, b] : pairs) {
    AddDiff({before.lines, before.first, a}, {after.lines, after.first, b},
            diff);
    before.first = a + 1;
    after.first = b + 1;
  }
  AddDiff(before, after, diff);
}

}  // namespace

std::vector<std::string> ToLines(const Json& json) {
  std::vector<std::string> lines;
  AddLines("", json, lines);
  return lines;
}

std::vector<std::string> DiffLines(const std::vector<std::string>& before,
                                   const std::vector<std::string>& after) {
  std::vector<std::string> diff;
  AddDiff({&before, 0, before.size()}, {&after, 0, after.size()}, diff);
  return diff;
}

}  // namespace t1000::recorder
