// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Tells those who read a page again what has changed.
#ifndef T1000_PAGE_CHANGES_H_
#define T1000_PAGE_CHANGES_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "page/snapshot.h"

namespace t1000 {

// What has changed from |before| to |now|, without a header:
//
//   Changed since you last read it: 3 of 41 lines (+ new, ~ changed, x gone).
//   Read the page with "full" to get all of it.
//     ... 12 lines as before
//     - list
//     ... 2 lines as before
//   x   - link "Old" [ref=e7]
//   +   - link "New" [ref=e41]
//     ... 20 lines as before
//   ~ - button "Save" [ref=e9] [disabled]
//     ... 4 lines as before
//
// The first two are one line. Whoever has the lines of |before| gets those of
// |now| from it. An element with the same reference is the same one. The
// elements around a change are told as well, without a mark. Of many lines in a
// row that are gone, only the first and the last are told, and the references
// of those between. After its mark every line of the page still starts with a
// dash, and ours do not.
//
// Nothing if so much has changed that the whole page is easier to read. There
// has to be a difference.
std::optional<std::string> DescribeChanges(
    const PageText& before,
    const PageText& now,
    const std::vector<bool>* known = nullptr,
    std::vector<bool>* told = nullptr);

struct ToldPage {
  std::string text;
  bool is_changes = false;  // And not the whole page.
  // So many lines of the page are known now to who has read it, from the top.
  size_t known_lines = 0;
  uint64_t number = 0;             // For SeenPages::Forget().
  std::vector<size_t> told_lines;  // Includes heading refs in the outline.
  std::string read_on{};  // Our hint, apart from page-owned words in |text|.
};

// What each caller has last seen of the page of one tab.
class SeenPages {
 public:
  // So many callers. Whose last reading is the oldest goes first.
  static constexpr size_t kMostCallers = 4;

  // What to tell |caller|, who has seen the page after this: the changes, or
  // the whole page if they have not seen it, or want it with |full|. |document|
  // is the page's number, see PageTree::first_document().
  ToldPage Tell(const std::string& caller,
                uint64_t document,
                std::shared_ptr<const PageText> page,
                size_t max_characters,
                bool full,
                size_t from = 0);

  // |caller| has not got what Tell() returned with this number, or, without
  // one, will not come back.
  void Forget(const std::string& caller, uint64_t number = 0);

 private:
  struct Seen {
    std::string caller;
    uint64_t document = 0;
    std::shared_ptr<const PageText> page;
    // If set, a reading was cut at this limit (which can itself be zero).
    std::optional<size_t> cut_at;
    uint64_t number = 0;
    std::vector<bool> known;  // Only whole lines actually sent to this caller.
  };

  std::vector<Seen> seen_;  // The newest last.
  uint64_t last_number_ = 0;
};

}  // namespace t1000

#endif  // T1000_PAGE_CHANGES_H_
