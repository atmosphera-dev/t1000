// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/refs.h"

#include <algorithm>
#include <charconv>

#include "page/roles.h"
#include "page/text.h"

namespace t1000 {
namespace {

// The number in "e12", or 0.
uint64_t ParseRef(std::string_view ref) {
  if (ref.size() < 2 || ref[0] != 'e' || ref[1] == '0') {
    return 0;
  }
  uint64_t number = 0;
  const char* const end = ref.data() + ref.size();
  const auto read = std::from_chars(ref.data() + 1, end, number);
  return read.ec == std::errc() && read.ptr == end ? number : 0;
}

// A snapshot tells such text on the line of the element itself. Boxes without a
// meaning do not count as elements. Inside of a control or a heading nothing
// does but other controls, and their names are text there. Looks at the first
// ones only: an element with more inside has lines of its own for that.
std::string TextInside(const PageTree& tree, const NodePlace& place) {
  constexpr size_t kMostNodes = 100;
  const RoleKind own = LookUpRole(place.node->role).kind;
  const bool takes_all = IsControl(own) || own == RoleKind::kHeading;
  const std::string own_name = Squeeze(place.node->name);
  std::string text;
  std::string line;  // Of the pieces so far: a price can come in several.
  const auto end_line = [&] {
    // What its own name says already is not told again.
    if (!line.empty() && (!takes_all || !HasWords(own_name, Squeeze(line)))) {
      text += line + "\n";
    }
    line.clear();
  };
  std::vector<NodePlace> left = {place};  // Nothing where a line ends.
  for (size_t seen = 0; !left.empty() && seen < kMostNodes;) {
    const NodePlace next = left.back();
    left.pop_back();
    if (!next) {
      end_line();
      continue;
    }
    ++seen;
    const RoleKind kind = LookUpRole(next.node->role).kind;
    if (kind == RoleKind::kText) {
      line += next.node->name;
      continue;
    }
    if (kind == RoleKind::kLineBreak) {
      line += " ";
      continue;
    }
    if (next.node != place.node) {
      const bool is_box = next.node->ignored || kind == RoleKind::kStructure;
      if (!is_box && kind == RoleKind::kDecoration) {
        continue;
      }
      const bool is_named = !next.node->ignored && !next.node->name.empty();
      if (!is_box || is_named || next.node->breaks_line) {
        end_line();
        left.push_back({});
      }
      if (!is_box && (!takes_all || IsControl(kind))) {
        continue;
      }
      if (takes_all && is_named) {
        line = next.node->name;
        end_line();
      }
    }
    const std::vector<NodePlace> inside = tree.ChildrenOf(next);
    left.insert(left.end(), inside.rbegin(), inside.rend());
  }
  end_line();
  return text;
}

}  // namespace

// Alloy describes a frame anew, with new incarnations for everything, when the
// view changes its size or a drop-down list opens. The elements themselves are
// still the same then. Chromium numbers those of the document with positive IDs
// that it does not use again in the life of the document, so they can be told.
// Negative IDs are made up for each description.
bool ElementRefs::StillThere(const PageTree& tree, Element& element) {
  const PageFrame* const frame = tree.FindFrame(element.key.first);
  if (!frame) {
    return true;  // Perhaps: it may be about to be described anew.
  }
  const NodePlace place = tree.Find(element.key.first, element.key.second);
  if (!place) {
    return false;
  }
  if (frame->incarnation != element.frame_incarnation) {
    if (place.node->id < 0 || place.node->role != element.role) {
      return false;
    }
    element.frame_incarnation = frame->incarnation;
    element.node_incarnation = place.node->incarnation;
  }
  return place.node->incarnation == element.node_incarnation;
}

ElementRefs::Look ElementRefs::LookOf(const PageTree& tree,
                                      const NodePlace& place) {
  const PageNode& node = *place.node;
  return {node.role,
          node.level,
          node.name,
          node.placeholder,
          node.value,
          node.states,
          node.checked,
          node.restriction,
          node.invalid,
          node.selected,
          node.scrollable,
          node.number,
          TextInside(tree, place)};
}

void ElementRefs::Follow(const PageTree& tree) {
  if (tree.first_document() != document_) {
    page_through_ = last_number_;
    document_ = tree.first_document();
    elements_.clear();
    numbers_.clear();
  }
  for (auto element = elements_.begin(); element != elements_.end();) {
    if (StillThere(tree, element->second)) {
      ++element;
    } else {
      numbers_.erase(element->second.key);
      element = elements_.erase(element);
    }
  }
}

std::string ElementRefs::RefFor(const PageTree& tree, const NodePlace& place) {
  const Key key(place.frame->id, place.node->id);
  uint64_t& number = numbers_[key];
  if (number == 0) {
    number = ++last_number_;
    elements_[number] = {key, place.frame->incarnation, place.node->incarnation,
                         place.node->role, LookOf(tree, place)};
  }
  return "e" + std::to_string(number);
}

void ElementRefs::Told(const PageTree& tree, std::string_view ref) {
  const auto found = elements_.find(ParseRef(ref));
  if (found == elements_.end()) {
    return;
  }
  const Key& key = found->second.key;
  if (const NodePlace place = tree.Find(key.first, key.second)) {
    found->second.look = LookOf(tree, place);
  }
}

RefResult ElementRefs::Resolve(const PageTree& tree,
                               std::string_view ref) const {
  const uint64_t number = ParseRef(ref);
  if (number == 0 || number > last_number_) {
    return {RefState::kUnknown, {}};
  }
  const auto found = elements_.find(number);
  if (found == elements_.end()) {
    return {RefState::kStale, {}, false, CauseOf(number)};
  }
  const Key& key = found->second.key;
  const NodePlace place = tree.Find(key.first, key.second);
  if (!place) {
    return {RefState::kStale, {}, false, CauseOf(number)};
  }
  return {RefState::kFound, place, LookOf(tree, place) != found->second.look};
}

RefCause ElementRefs::CauseOf(std::string_view ref) const {
  const uint64_t number = ParseRef(ref);
  return number == 0 || number > last_number_ ? RefCause::kElement
                                              : CauseOf(number);
}

void ElementRefs::Navigated(RefCause cause, uint64_t through) {
  if (cause == RefCause::kHistory) {
    history_through_ = std::max(history_through_, through);
  } else if (cause == RefCause::kForward) {
    forward_through_ = std::max(forward_through_, through);
  } else if (cause == RefCause::kReload) {
    reload_through_ = std::max(reload_through_, through);
  }
}

RefCause ElementRefs::CauseOf(uint64_t number) const {
  if (number <= history_through_) {
    return RefCause::kHistory;
  }
  if (number <= forward_through_) {
    return RefCause::kForward;
  }
  if (number <= reload_through_) {
    return RefCause::kReload;
  }
  return number <= page_through_ ? RefCause::kPage : RefCause::kElement;
}

}  // namespace t1000
