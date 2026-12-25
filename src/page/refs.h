// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PAGE_REFS_H_
#define T1000_PAGE_REFS_H_

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>

#include "page/tree.h"

namespace t1000 {

enum class RefState {
  kFound,
  kStale,    // There was such an element, but it or its page is gone.
  kUnknown,  // This tab never had such a reference.
};

struct RefResult {
  RefState state = RefState::kUnknown;
  NodePlace place;  // Of a found one. Valid until the next update.
};

// Short names, like "e12", for the elements of one tab. A reference means one
// element for as long as that exists, and never another one.
class ElementRefs {
 public:
  // Call this after each update that |tree| applied, with the same tree.
  void Follow(const PageTree& tree);

  // The reference of an element in |tree|, a new one if it has none yet.
  std::string RefFor(const NodePlace& place);

  RefResult Resolve(const PageTree& tree, std::string_view ref) const;

 private:
  using Key = std::pair<std::string, int32_t>;  // Frame and node ID.

  struct Element {
    Key key;
    uint64_t frame_incarnation = 0;
    uint64_t node_incarnation = 0;
    std::string role;
  };

  static bool StillThere(const PageTree& tree, Element& element);

  uint64_t document_ = 0;
  uint64_t last_number_ = 0;
  std::map<uint64_t, Element> elements_;
  std::map<Key, uint64_t> numbers_;
};

}  // namespace t1000

#endif  // T1000_PAGE_REFS_H_
