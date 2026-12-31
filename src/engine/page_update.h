// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_PAGE_UPDATE_H_
#define T1000_ENGINE_PAGE_UPDATE_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "engine/session_clock.h"

namespace t1000 {

// What a page consists of, as an engine tells it: its accessibility tree, one
// for each frame. Roles, states and actions have Chromium's names.

// In CSS pixels from the upper left corner of the view.
struct PageRect {
  double x = 0;
  double y = 0;
  double width = 0;
  double height = 0;
};

enum class Checked { kNone, kFalse, kTrue, kMixed };
enum class Restriction { kNone, kReadOnly, kDisabled };
// Where a name comes from, as far as it matters here.
enum class NameSource { kOther, kContents, kPlaceholder };

// How far something is scrolled along one axis, in the page's pixels.
struct ScrollRange {
  int position = 0;
  int min = 0;
  int max = 0;
};

struct PageNode {
  // Unique in its frame at any time, never 0. An ID may come back for another
  // node, which then has another |incarnation|.
  int32_t id = 0;
  uint64_t incarnation = 0;
  std::vector<int32_t> children;
  std::string child_frame;  // The frame shown inside, or "".

  std::string role;
  std::string name;
  NameSource name_source = NameSource::kOther;
  std::string value;
  std::string placeholder;
  std::string url;  // Of a link without a name, or "".
  std::vector<int32_t> labelled_by;
  // Not meant to be told to a reader. Its children may be.
  bool ignored = false;

  std::vector<std::string> states;
  std::vector<std::string> actions;
  Checked checked = Checked::kNone;
  Restriction restriction = Restriction::kNone;
  bool invalid = false;
  bool selected = false;
  bool clickable = false;  // A click on it does something, as far as is known.
  bool scrollable = false;
  bool breaks_line = false;  // Starts a new line, and so does what follows.
  int level = 0;             // Of a heading or tree item, or 0.
  std::optional<ScrollRange> scroll_x;
  std::optional<ScrollRange> scroll_y;
  std::optional<double> number;  // Of a slider or a similar element.

  std::optional<PageRect> bounds;  // Nothing if the engine cannot tell.
};

struct PageFrame {
  std::string id;
  uint64_t incarnation = 0;
  std::string parent;  // "" for the main frame.
  int32_t root = 0;
  int32_t focus = 0;          // Or 0.
  std::string focused_frame;  // Or "".
  bool loaded = false;
  std::vector<PageNode> nodes;  // The root and everything below it.
};

struct PageUpdate {
  uint64_t sequence = 0;  // Grows by one with each update the engine makes.
  uint64_t document = 0;
  uint64_t geometry =
      0;  // Elements move only when this or their bounds change.
  // When the engine sent it, on the session's own clock. It may have looked at
  // the page a little earlier.
  uint64_t capture_time_us = 0;
  // For the same time on this machine's clock. Null if the engine has none.
  std::shared_ptr<const SessionClock> clock = {};
  // |frames| is the whole page. Otherwise it replaces or adds single frames,
  // and those in |removed| are gone.
  bool complete = false;
  std::string main_frame;  // "" while there is none.
  bool focused = false;    // The view has the keyboard focus.
  std::vector<PageFrame> frames;
  std::vector<std::string> removed;
};

}  // namespace t1000

#endif  // T1000_ENGINE_PAGE_UPDATE_H_
