// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/refs.h"

#include <charconv>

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

}  // namespace

// Alloy describes a frame anew, with new incarnations for everything, when the
// view changes its size, a drop-down list opens or another frame loads. The
// elements themselves are still the same then. Chromium numbers those of the
// document with positive IDs that it does not use again in the life of the
// document, so they can be told. Negative IDs are made up for each description.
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

ElementRefs::Look ElementRefs::LookOf(const PageNode& node) {
  return {node.role,    node.level,    node.name,       node.placeholder,
          node.value,   node.states,   node.checked,    node.restriction,
          node.invalid, node.selected, node.scrollable, node.number};
}

void ElementRefs::Follow(const PageTree& tree) {
  if (tree.document() != document_) {
    document_ = tree.document();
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

std::string ElementRefs::RefFor(const NodePlace& place) {
  const Key key(place.frame->id, place.node->id);
  uint64_t& number = numbers_[key];
  if (number == 0) {
    number = ++last_number_;
    elements_[number] = {key, place.frame->incarnation, place.node->incarnation,
                         place.node->role, LookOf(*place.node)};
  } else {
    elements_[number].look = LookOf(*place.node);
  }
  return "e" + std::to_string(number);
}

RefResult ElementRefs::Resolve(const PageTree& tree,
                               std::string_view ref) const {
  const uint64_t number = ParseRef(ref);
  if (number == 0 || number > last_number_) {
    return {RefState::kUnknown, {}};
  }
  const auto found = elements_.find(number);
  if (found == elements_.end()) {
    return {RefState::kStale, {}};
  }
  const Key& key = found->second.key;
  const NodePlace place = tree.Find(key.first, key.second);
  if (!place) {
    return {RefState::kStale, {}};
  }
  return {RefState::kFound, place, LookOf(*place.node) != found->second.look};
}

}  // namespace t1000
