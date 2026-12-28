// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PAGE_TREE_H_
#define T1000_PAGE_TREE_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "engine/page_update.h"

namespace t1000 {

// One node with the frame it belongs to. Valid until the next update.
struct NodePlace {
  const PageFrame* frame = nullptr;
  const PageNode* node = nullptr;

  explicit operator bool() const { return node != nullptr; }
};

// The page of a tab as it is now, kept up to date from the engine's updates.
// An update that does not fit changes nothing: the last good state stays, and
// the tree is stale until a complete update arrives.
class PageTree {
 public:
  enum class Outcome {
    kApplied,
    kIgnored,     // Older than what is here, or no help while stale.
    kDoesNotFit,  // Ask the engine for a complete update.
  };

  Outcome Apply(PageUpdate update);
  // The engine lost an update.
  void MarkStale() { stale_ = true; }
  // A navigation has ended without a page, like one that leads to a download.
  // The page that was there goes on then, and the engine gives it this number.
  // That may come before or after this end.
  void NavigationEndedAs(uint64_t document);

  bool stale() const { return stale_; }
  uint64_t document() const { return document_; }
  // The number the page had when it was first described. See
  // NavigationEndedAs(). That of the page before while there is no root yet.
  uint64_t first_document() const { return first_document_; }
  uint64_t geometry() const { return geometry_; }
  // Grows with every update that changes the page.
  uint64_t sequence() const { return sequence_; }

  // Nothing while the engine has not described the page yet, for example right
  // after a navigation.
  NodePlace Root() const;
  NodePlace Find(const std::string& frame, int32_t node) const;
  // What is inside |place|: a child node of the same frame, or the root of the
  // frame it shows.
  std::vector<NodePlace> ChildrenOf(const NodePlace& place) const;
  // The node that contains |place|, across frames.
  NodePlace ParentOf(const NodePlace& place) const;
  // The node with the keyboard focus, if the view has it.
  NodePlace Focused() const;

  // Whether the content of every frame that is shown somewhere is here.
  bool HasAllFrames() const;
  // Whether one of those that are here has not loaded yet. Its description may
  // have only the start of it.
  bool HasLoadingFrame() const;
  // Null if there is no such frame.
  const PageFrame* FindFrame(const std::string& frame) const;

 private:
  // Where a frame is shown: a node of its parent frame.
  using Host = std::pair<std::string, int32_t>;

  struct Frame {
    PageFrame data;
    std::unordered_map<int32_t, size_t> index;     // Into |data.nodes|.
    std::unordered_map<int32_t, int32_t> parents;  // The root has none.
    std::vector<int32_t> hosting;  // Nodes that show another frame.
  };
  using Frames = std::map<std::string, std::shared_ptr<const Frame>>;

  // Null if the nodes are not one tree.
  static std::shared_ptr<const Frame> IndexFrame(PageFrame data);
  // Nothing if a frame is shown twice, by a frame that is not its parent, or
  // inside itself.
  static std::optional<std::map<std::string, Host>> FindHosts(
      const Frames& frames);

  void FindFirstDocument();

  bool stale_ = false;
  uint64_t sequence_ = 0;
  uint64_t document_ = 0;
  uint64_t first_document_ = 0;
  uint64_t numbered_ = 0;  // The last document that had a root.
  // What |first_document_| is if it turns out that the same page goes on.
  uint64_t first_if_same_ = 0;
  uint64_t without_page_ = 0;
  std::pair<std::string, int32_t> root_;  // The last one: its frame and node.
  uint64_t geometry_ = 0;
  std::string main_frame_;
  bool focused_ = false;
  Frames frames_;
  std::map<std::string, Host> hosts_;
};

}  // namespace t1000

#endif  // T1000_PAGE_TREE_H_
