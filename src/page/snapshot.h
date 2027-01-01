// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PAGE_SNAPSHOT_H_
#define T1000_PAGE_SNAPSHOT_H_

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "page/refs.h"
#include "page/tree.h"

namespace t1000 {

struct SnapshotOptions {
  // Only what one can act on, as a flat list.
  bool interactive_only = false;
  // Leaves out what is nested deeper. 1 is just the outermost elements, 0 means
  // no limit.
  size_t max_depth = 0;
  // Of everything below the header, but for our hints at the end, which say
  // what is cut.
  size_t max_characters = 12000;
};

// What a snapshot says about the tab.
struct SnapshotHeader {
  std::string title;
  std::string tab;
  bool loading = false;
};

// One line of a snapshot.
struct PageLine {
  size_t depth = 0;
  std::string text;  // From its dash on.
  std::string ref;   // "" if it has none.
  bool is_text = false;
  bool is_shortened = false;  // Its name or value is cut.

  bool operator==(const PageLine&) const = default;
};

// A snapshot with all its lines, see DescribePage().
struct PageText {
  std::string header;
  std::vector<PageLine> lines;
  std::string instead;     // What to say if there are no lines.
  size_t below_depth = 0;  // So many are left out,
  size_t too_deep = 0;     // and so many elements that nobody can ask for.
  std::string tab;         // For continuation hints.
};

// The line as it stands in a snapshot, without its end.
std::string LineOf(const PageLine& line);

// The first lines of the page with at most so many characters.
struct PageStart {
  std::string text;
  size_t lines = 0;  // So many of them are whole.
};
PageStart StartOf(const PageText& page, size_t max_characters);

// The same with the header and our hints, which say what is left out.
PageStart DescribeStart(const PageText& page, size_t max_characters);

// A part with whole lines. |from| is zero-based; a single oversized first line
// is allowed when |whole_first|, so continuation can always make progress.
PageStart ReadPart(const PageText& page,
                   size_t from,
                   size_t max_characters,
                   bool whole_first);
// Up to 20 headings of the rest, with their references and one-based lines.
std::vector<size_t> RemainingHeadings(const PageText& page, size_t from);
// Our continuation hint alone. Page-owned heading labels stay out of it so a
// client adapter can translate command names without changing the page.
std::string ReadOn(const PageText& page, size_t from);

// Our hints at the end of a snapshot, after an empty line, or "".
std::string NotesOn(size_t lines_cut,
                    size_t below_depth,
                    bool has_shortened,
                    size_t too_deep);

// All lines of what DescribePage() describes, whatever |options| say about
// characters. Nobody counts as told of them yet.
PageText ReadLines(const PageTree& tree,
                   const NodePlace& root,
                   const SnapshotHeader& header,
                   const SnapshotOptions& options,
                   ElementRefs& refs);

// Somebody has been told of the first |count| lines.
void TellRefs(const PageTree& tree,
              const PageText& page,
              size_t count,
              ElementRefs& refs);

// The page, or just the element |root| if it is set, as text for an agent:
//
//   Page: "Orders"
//   Tab: t-0123, viewport 1280x800, scrolled down 0 of 3000
//
//   - heading "Orders" [ref=e1] [level=1]
//   - list
//     - link "Home" [ref=e2]
//     - listitem: Some text
//   - textbox "Email" [ref=e3] [required]: "a@b.c"
//
// One line per element, two spaces per level. In quotes: its name, and after a
// colon its value. Without quotes: text on the page. Every line about the page
// starts with a dash; the others are ours.
//
// Elements that are told get a reference from |refs| if one can act on them or
// scroll them, and so do headings and landmarks, and those whose name or value
// is cut, since the whole of it takes a snapshot of the element.
std::string DescribePage(const PageTree& tree,
                         const NodePlace& root,
                         const SnapshotHeader& header,
                         const SnapshotOptions& options,
                         ElementRefs& refs);

// Just the element, with everything in it.
std::string DescribeElement(const PageTree& tree,
                            const NodePlace& element,
                            ElementRefs& refs);

struct ElementQuery {
  // As a snapshot calls it, like "button". "text" is plain text, also on the
  // line of an item, and that of a heading, a link or a button. "" is any.
  std::string role;
  // Part of its name, its value or the text on its line, on one line itself.
  std::string text;
};

struct FoundElement {
  std::string ref;   // "" if a snapshot gives it none.
  std::string text;  // Its line in a snapshot, or a whole snapshot of it.
};

// The first one in a snapshot of the page that fits.
std::optional<FoundElement> FindElement(const PageTree& tree,
                                        const ElementQuery& query,
                                        ElementRefs& refs);

// What somebody may have meant if there is none: the first |most| elements that
// have the text, in small or capital letters, but another role, or else the
// role and another text. Each like "a heading \"Prices\" [ref=e5]".
std::vector<std::string> FindSimilar(const PageTree& tree,
                                     const ElementQuery& query,
                                     size_t most,
                                     ElementRefs& refs);

}  // namespace t1000

#endif  // T1000_PAGE_SNAPSHOT_H_
