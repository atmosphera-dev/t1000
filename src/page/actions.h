// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PAGE_ACTIONS_H_
#define T1000_PAGE_ACTIONS_H_

#include <optional>
#include <string>

#include "input/gestures.h"
#include "input/input_queue.h"
#include "page/tree.h"

namespace t1000 {

enum class ElementAction {
  // As a click does, but wherever the element is. An option of a drop-down list
  // is chosen, whether the list is open or not.
  kPress,
  kFocus,
  kSetValue,    // Replaces what a field or slider holds.
  kSelectText,  // In a field or an editor.
  kExpand,      // Nothing happens if it is as wanted already.
  kCollapse,
  kIncrement,
  kDecrement,
  kScrollIntoView,
  // With the mouse. These need a place on the screen, so they scroll there
  // first. What is there then gets it, also if that is something else.
  kHover,
  kClick,
  kDoubleClick,
};
inline constexpr ElementAction kElementActions[] = {
    ElementAction::kPress,          ElementAction::kSetValue,
    ElementAction::kFocus,          ElementAction::kSelectText,
    ElementAction::kExpand,         ElementAction::kCollapse,
    ElementAction::kIncrement,      ElementAction::kDecrement,
    ElementAction::kScrollIntoView, ElementAction::kHover,
    ElementAction::kClick,          ElementAction::kDoubleClick,
};

// As page.act calls it, like "set-value".
const char* NameOf(ElementAction action);

// In UTF-16 units, as pages count.
struct TextRange {
  int start = 0;
  int end = 0;
};

struct ElementOperation {
  std::string ref;
  ElementAction action = ElementAction::kPress;
  std::string value;  // For kSetValue.
  // For kSelectText, in plain text fields only. Without it, all is selected
  // with the keyboard: the engine tells of a new text only after a while, so
  // its length is not known for sure.
  std::optional<TextRange> range;
};

// What to send to carry out |operation| on |place|, as |tree| describes it. To
// select all, this is the focus, and Control+a has to follow. Not for the
// actions that need the pointer or scroll, see page/scrolling.h, nor for the
// value of a list to choose from, see page/options.h.
StepResult ActOn(const PageTree& tree,
                 const NodePlace& place,
                 const ElementOperation& operation);

// The names of the actions that |place| can do now, in quotes, or "" if it is
// disabled.
std::string DescribeActions(const PageTree& tree, const NodePlace& place);

// The drop-down list that |place| is an option of, or nothing.
NodePlace ChoiceOf(const PageTree& tree, const NodePlace& place);

// Whether |action| on |place| is done so that the keys that come next go there.
bool PreparesForKeys(const NodePlace& place, ElementAction action);

// Whether it is done with the pointer and not by the engine.
bool NeedsPointer(ElementAction action);

// Whether keys go to |place|, or to something in it.
bool HasFocus(const PageTree& tree, const NodePlace& place);

// Where to point at it: the part that is in view, or nothing.
std::optional<PointerTarget> TargetOn(const PageTree& tree,
                                      const NodePlace& place);

}  // namespace t1000

#endif  // T1000_PAGE_ACTIONS_H_
