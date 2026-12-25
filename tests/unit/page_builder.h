// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Builds page updates for tests.
#ifndef T1000_TESTS_UNIT_PAGE_BUILDER_H_
#define T1000_TESTS_UNIT_PAGE_BUILDER_H_

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "engine/page_update.h"

namespace t1000 {

// A node and everything below it, before it is put into a frame.
struct Element {
  PageNode node;
  std::vector<Element> inside;

  Element With(const std::function<void(PageNode&)>& change) && {
    change(node);
    return std::move(*this);
  }
};

// The incarnation is 1.
inline Element Make(int32_t id,
                    const std::string& role,
                    const std::string& name = "",
                    std::vector<Element> inside = {}) {
  Element element;
  element.node.id = id;
  element.node.incarnation = 1;
  element.node.role = role;
  element.node.name = name;
  element.inside = std::move(inside);
  return element;
}

inline void AddTo(PageFrame& frame, const Element& element) {
  PageNode node = element.node;
  for (const Element& child : element.inside) {
    node.children.push_back(child.node.id);
  }
  frame.nodes.push_back(std::move(node));
  for (const Element& child : element.inside) {
    AddTo(frame, child);
  }
}

// The incarnation is 1.
inline PageFrame MakeFrame(const std::string& id,
                           const Element& root,
                           const std::string& parent = "") {
  PageFrame frame;
  frame.id = id;
  frame.incarnation = 1;
  frame.parent = parent;
  frame.root = root.node.id;
  frame.loaded = true;
  AddTo(frame, root);
  return frame;
}

// The main frame is "main", the document 1.
inline PageUpdate WholePage(uint64_t sequence, std::vector<PageFrame> frames) {
  PageUpdate update;
  update.sequence = sequence;
  update.document = 1;
  update.geometry = 1;
  update.complete = true;
  update.main_frame = "main";
  update.frames = std::move(frames);
  return update;
}

inline PageUpdate PageChange(uint64_t sequence,
                             std::vector<PageFrame> frames,
                             std::vector<std::string> removed = {}) {
  PageUpdate update = WholePage(sequence, std::move(frames));
  update.complete = false;
  update.removed = std::move(removed);
  return update;
}

}  // namespace t1000

#endif  // T1000_TESTS_UNIT_PAGE_BUILDER_H_
