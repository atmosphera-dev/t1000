// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/tree.h"

#include <algorithm>
#include <set>

namespace t1000 {

std::shared_ptr<const PageTree::Frame> PageTree::IndexFrame(PageFrame data) {
  auto frame = std::make_shared<Frame>();
  frame->data = std::move(data);
  const std::vector<PageNode>& nodes = frame->data.nodes;
  frame->index.reserve(nodes.size());
  for (size_t i = 0; i < nodes.size(); ++i) {
    if (nodes[i].id == 0 || !frame->index.emplace(nodes[i].id, i).second) {
      return nullptr;
    }
    if (!nodes[i].child_frame.empty()) {
      frame->hosting.push_back(nodes[i].id);
    }
  }
  if (frame->data.id.empty() || !frame->index.contains(frame->data.root)) {
    return nullptr;
  }
  // With one parent for each node but the root, all that is left to rule out is
  // a circle, which cannot be reached from the root.
  frame->parents.reserve(nodes.size());
  for (const PageNode& node : nodes) {
    for (const int32_t child : node.children) {
      if (child == frame->data.root || !frame->index.contains(child) ||
          !frame->parents.emplace(child, node.id).second) {
        return nullptr;
      }
    }
  }
  size_t reached = 0;
  std::vector<int32_t> open{frame->data.root};
  while (!open.empty()) {
    const PageNode& node = nodes[frame->index.at(open.back())];
    open.pop_back();
    ++reached;
    open.insert(open.end(), node.children.begin(), node.children.end());
  }
  return reached == nodes.size() ? frame : nullptr;
}

std::optional<std::map<std::string, PageTree::Host>> PageTree::FindHosts(
    const Frames& frames) {
  std::map<std::string, Host> hosts;
  for (const auto& [id, frame] : frames) {
    for (const int32_t node : frame->hosting) {
      const std::string& child =
          frame->data.nodes[frame->index.at(node)].child_frame;
      const auto found = frames.find(child);
      // The engine may tell of a frame's place before its content.
      if (found != frames.end() &&
          (found->second->data.parent != id ||
           !hosts.emplace(child, Host(id, node)).second)) {
        return std::nullopt;
      }
    }
  }
  for (const auto& [id, frame] : frames) {
    std::set<std::string> seen{id};
    for (auto host = hosts.find(id); host != hosts.end();
         host = hosts.find(host->second.first)) {
      if (!seen.insert(host->second.first).second) {
        return std::nullopt;
      }
    }
  }
  return hosts;
}

PageTree::Outcome PageTree::Apply(PageUpdate update) {
  if (update.sequence <= sequence_ || (stale_ && !update.complete)) {
    return Outcome::kIgnored;
  }
  // The first update has to be complete too.
  if (!update.complete &&
      (sequence_ == 0 || update.sequence != sequence_ + 1)) {
    stale_ = true;
    return Outcome::kDoesNotFit;
  }
  Frames frames;
  if (!update.complete) {
    frames = frames_;
    for (const std::string& id : update.removed) {
      frames.erase(id);
    }
  }
  std::set<std::string> replaced;
  for (PageFrame& data : update.frames) {
    const std::string id = data.id;
    auto frame = IndexFrame(std::move(data));
    if (!frame || !replaced.insert(id).second) {
      stale_ = true;
      return Outcome::kDoesNotFit;
    }
    frames[id] = std::move(frame);
  }
  auto hosts = FindHosts(frames);
  if (!hosts) {
    stale_ = true;
    return Outcome::kDoesNotFit;
  }
  stale_ = false;
  sequence_ = update.sequence;
  document_ = update.document;
  geometry_ = update.geometry;
  main_frame_ = update.main_frame;
  focused_ = update.focused;
  frames_ = std::move(frames);
  hosts_ = std::move(*hosts);
  FindFirstDocument();
  return Outcome::kApplied;
}

void PageTree::NavigationEndedAs(uint64_t document) {
  without_page_ = document;
  if (numbered_ == document) {
    first_document_ = first_if_same_;
  }
}

// Another page has another main frame and other nodes. So one that was stopped
// while it loaded, which also ends a navigation, is not taken for the one
// before.
void PageTree::FindFirstDocument() {
  const NodePlace root = Root();
  if (!root) {
    return;
  }
  std::pair<std::string, int32_t> now(root.frame->id, root.node->id);
  const bool looks_the_same = now == root_;
  if (document_ != numbered_) {
    first_if_same_ = looks_the_same ? first_document_ : document_;
    first_document_ = document_ == without_page_ ? first_if_same_ : document_;
  } else if (!looks_the_same) {
    first_if_same_ = first_document_;
  }
  numbered_ = document_;
  root_ = std::move(now);
}

bool PageTree::HasAllFrames() const {
  for (const auto& [id, frame] : frames_) {
    for (const int32_t node : frame->hosting) {
      if (!frames_.contains(
              frame->data.nodes[frame->index.at(node)].child_frame)) {
        return false;
      }
    }
  }
  return true;
}

bool PageTree::HasLoadingFrame() const {
  return std::any_of(hosts_.begin(), hosts_.end(), [this](const auto& host) {
    return !frames_.at(host.first)->data.loaded;
  });
}

const PageFrame* PageTree::FindFrame(const std::string& frame) const {
  const auto found = frames_.find(frame);
  return found == frames_.end() ? nullptr : &found->second->data;
}

NodePlace PageTree::Root() const {
  const PageFrame* const main = FindFrame(main_frame_);
  return main ? Find(main->id, main->root) : NodePlace();
}

NodePlace PageTree::Find(const std::string& frame, int32_t node) const {
  const auto found = frames_.find(frame);
  if (found == frames_.end()) {
    return {};
  }
  const auto index = found->second->index.find(node);
  if (index == found->second->index.end()) {
    return {};
  }
  return {&found->second->data, &found->second->data.nodes[index->second]};
}

std::vector<NodePlace> PageTree::ChildrenOf(const NodePlace& place) const {
  std::vector<NodePlace> children;
  children.reserve(place.node->children.size());
  for (const int32_t child : place.node->children) {
    children.push_back(Find(place.frame->id, child));
  }
  if (const PageFrame* const shown = FindFrame(place.node->child_frame)) {
    children.push_back(Find(shown->id, shown->root));
  }
  return children;
}

NodePlace PageTree::ParentOf(const NodePlace& place) const {
  const Frame& frame = *frames_.at(place.frame->id);
  const auto parent = frame.parents.find(place.node->id);
  if (parent != frame.parents.end()) {
    return Find(place.frame->id, parent->second);
  }
  const auto host = hosts_.find(place.frame->id);
  return host == hosts_.end() ? NodePlace()
                              : Find(host->second.first, host->second.second);
}

NodePlace PageTree::Focused() const {
  const PageFrame* const main = FindFrame(main_frame_);
  if (!main || !focused_) {
    return {};
  }
  // Only the main frame knows which frame has the focus. The others may still
  // have a node that had it once.
  const PageFrame* const frame =
      main->focused_frame.empty() ? main : FindFrame(main->focused_frame);
  return frame ? Find(frame->id, frame->focus) : NodePlace();
}

}  // namespace t1000
