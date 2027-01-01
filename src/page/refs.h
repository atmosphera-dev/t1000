// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PAGE_REFS_H_
#define T1000_PAGE_REFS_H_

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "page/tree.h"

namespace t1000 {

enum class RefState {
  kFound,
  kStale,    // There was such an element, but it or its page is gone.
  kUnknown,  // This tab never had such a reference.
};

enum class RefCause { kElement, kPage, kHistory, kForward, kReload };

struct RefResult {
  RefState state = RefState::kUnknown;
  NodePlace place;  // Of a found one. Valid until the next update.
  // It is not as it was when somebody was last told about it.
  bool changed = false;
  RefCause cause = RefCause::kElement;
};

// Short names, like "e12", for the elements of one tab. A reference means one
// element for as long as that exists, and never another one.
class ElementRefs {
 public:
  // Call this after each update that |tree| applied, with the same tree.
  void Follow(const PageTree& tree);

  // The reference of an element, a new one if it has none yet.
  std::string RefFor(const PageTree& tree, const NodePlace& place);
  // Somebody has been told about the element as it is now.
  void Told(const PageTree& tree, std::string_view ref);

  RefResult Resolve(const PageTree& tree, std::string_view ref) const;
  // The recorded reason an issued reference is gone, even before a new tree.
  // Invalid or unissued references have no recorded cause (kElement).
  RefCause CauseOf(std::string_view ref) const;
  uint64_t last_number() const { return last_number_; }
  // A confirmed navigation. Only references from before its request are
  // covered, even if the new page was read before the load answer arrived.
  void Navigated(RefCause cause, uint64_t through);

 private:
  using Key = std::pair<std::string, int32_t>;  // Frame and node ID.

  // What a snapshot tells of an element on its own line.
  struct Look {
    std::string role;
    int level = 0;
    std::string name;
    std::string placeholder;
    std::string value;
    std::vector<std::string> states;
    Checked checked = Checked::kNone;
    Restriction restriction = Restriction::kNone;
    bool invalid = false;
    bool selected = false;
    bool scrollable = false;
    std::optional<double> number;
    std::string text;  // Inside, but in no element of its own.

    bool operator==(const Look&) const = default;
  };

  struct Element {
    Key key;
    uint64_t frame_incarnation = 0;
    uint64_t node_incarnation = 0;
    std::string role;
    Look look;  // At the last Told(), or when it got its reference.
  };

  static Look LookOf(const PageTree& tree, const NodePlace& place);

  static bool StillThere(const PageTree& tree, Element& element);
  RefCause CauseOf(uint64_t number) const;

  uint64_t document_ = 0;
  uint64_t last_number_ = 0;
  uint64_t page_through_ = 0;
  uint64_t history_through_ = 0;
  uint64_t forward_through_ = 0;
  uint64_t reload_through_ = 0;
  std::map<uint64_t, Element> elements_;
  std::map<Key, uint64_t> numbers_;
};

}  // namespace t1000

#endif  // T1000_PAGE_REFS_H_
