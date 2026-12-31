// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/actions.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string_view>
#include <variant>
#include <vector>

#include "core/utf8.h"
#include "page/bounds.h"
#include "page/options.h"
#include "page/roles.h"

namespace t1000 {
namespace {

bool Has(const std::vector<std::string>& words, std::string_view word) {
  return std::find(words.begin(), words.end(), word) != words.end();
}

InputResult Unsupported(const std::string& why) {
  return {InputError::kUnsupported, why};
}

SendIt Do(const PageTree& tree,
          const NodePlace& place,
          const std::string& action) {
  ElementInput input;
  input.frame = place.frame->id;
  input.frame_incarnation = place.frame->incarnation;
  input.node = place.node->id;
  input.node_incarnation = place.node->incarnation;
  input.action = action;
  return {input, tree.geometry()};
}

StepResult SetValue(const PageTree& tree,
                    const NodePlace& place,
                    const std::string& value) {
  const PageNode& node = *place.node;
  if (node.restriction == Restriction::kReadOnly) {
    return Unsupported("it is read-only");
  }
  if (IsChoice(place)) {
    return Unsupported("its value is one of its options");
  }
  if (!Has(node.actions, "setValue") && !Has(node.states, "editable")) {
    return Unsupported("it holds no value that can be set");
  }
  SendIt send = Do(tree, place, "set-value");
  std::get<ElementInput>(send.input).value = value;
  return send;
}

StepResult SelectText(const PageTree& tree,
                      const NodePlace& place,
                      const std::optional<TextRange>& range) {
  const PageNode& node = *place.node;
  if (!Has(node.states, "editable")) {
    return Unsupported("it holds no text that can be edited");
  }
  if (!range) {
    return Do(tree, place, "focus");
  }
  if (Has(node.states, "richlyEditable")) {
    return Unsupported("parts can be selected in plain text fields only");
  }
  const int length = static_cast<int>(CountUtf16(node.value));
  if (range->start < 0 || range->end < range->start || range->end > length) {
    return InputResult{InputError::kBadInput,
                       "the text has " + std::to_string(length) + " units"};
  }
  SendIt send = Do(tree, place, "selection");
  auto& input = std::get<ElementInput>(send.input);
  input.selection_start = range->start;
  input.selection_end = range->end;
  return send;
}

// Alloy's "expand" is a click, which would close what is open.
StepResult Open(const PageTree& tree, const NodePlace& place, bool open) {
  const std::vector<std::string>& states = place.node->states;
  if (Has(states, open ? "expanded" : "collapsed")) {
    return NothingToDo();
  }
  if (Has(states, open ? "collapsed" : "expanded")) {
    return Do(tree, place, open ? "expand" : "collapse");
  }
  return Unsupported("it does not open or close");
}

StepResult Step(const PageTree& tree,
                const NodePlace& place,
                const std::string& action) {
  return Has(place.node->actions, action)
             ? StepResult(Do(tree, place, action))
             : Unsupported("its value does not go in steps");
}

// Whether it is worth trying. Nearly anything can be pressed, but that does
// nothing to most of a page.
bool Offers(const PageTree& tree,
            const NodePlace& place,
            ElementAction action) {
  const PageNode& node = *place.node;
  if (node.restriction == Restriction::kDisabled) {
    return false;
  }
  switch (action) {
    case ElementAction::kPress:
      return node.clickable || Has(node.actions, "default") ||
             IsControl(LookUpRole(node.role).kind);
    case ElementAction::kSetValue:
      if (IsChoice(place)) {
        return node.restriction != Restriction::kReadOnly &&
               CanChoose(OptionsOf(tree, place));
      }
      break;
    case ElementAction::kScrollIntoView:
    case ElementAction::kHover:
    case ElementAction::kClick:
    case ElementAction::kDoubleClick:
      return true;
    default:
      break;
  }
  return !std::holds_alternative<InputResult>(
      ActOn(tree, place, {"", action, "", {}}));
}

}  // namespace

const char* NameOf(ElementAction action) {
  switch (action) {
    case ElementAction::kPress:
      return "press";
    case ElementAction::kFocus:
      return "focus";
    case ElementAction::kSetValue:
      return "set-value";
    case ElementAction::kSelectText:
      return "select-text";
    case ElementAction::kExpand:
      return "expand";
    case ElementAction::kCollapse:
      return "collapse";
    case ElementAction::kIncrement:
      return "increment";
    case ElementAction::kDecrement:
      return "decrement";
    case ElementAction::kScrollIntoView:
      return "scroll-into-view";
    case ElementAction::kHover:
      return "hover";
    case ElementAction::kClick:
      return "click";
    case ElementAction::kDoubleClick:
      return "double-click";
  }
  std::abort();
}

StepResult ActOn(const PageTree& tree,
                 const NodePlace& place,
                 const ElementOperation& operation) {
  if (place.node->restriction == Restriction::kDisabled) {
    return Unsupported("it is disabled");
  }
  switch (operation.action) {
    case ElementAction::kPress:
      return Do(tree, place, "default");
    case ElementAction::kFocus:
      return Has(place.node->states, "focusable")
                 ? StepResult(Do(tree, place, "focus"))
                 : Unsupported("it cannot have the focus");
    case ElementAction::kSetValue:
      return SetValue(tree, place, operation.value);
    case ElementAction::kSelectText:
      return SelectText(tree, place, operation.range);
    case ElementAction::kExpand:
      return Open(tree, place, true);
    case ElementAction::kCollapse:
      return Open(tree, place, false);
    case ElementAction::kIncrement:
      return Step(tree, place, "increment");
    case ElementAction::kDecrement:
      return Step(tree, place, "decrement");
    case ElementAction::kScrollIntoView:
    case ElementAction::kHover:
    case ElementAction::kClick:
    case ElementAction::kDoubleClick:
      break;
  }
  return Unsupported("it needs the pointer");
}

std::string DescribeActions(const PageTree& tree, const NodePlace& place) {
  std::string names;
  for (const ElementAction action : kElementActions) {
    if (Offers(tree, place, action)) {
      names +=
          (names.empty() ? "\"" : ", \"") + std::string(NameOf(action)) + "\"";
    }
  }
  return names;
}

NodePlace ChoiceOf(const PageTree& tree, const NodePlace& place) {
  if (place.node->role != "menuListOption") {
    return {};
  }
  NodePlace above = tree.ParentOf(place);
  while (above && above.node->role != "comboBoxSelect") {
    above = tree.ParentOf(above);
  }
  return above;
}

bool PreparesForKeys(const NodePlace& place, ElementAction action) {
  return action == ElementAction::kFocus ||
         action == ElementAction::kSelectText ||
         (action == ElementAction::kPress &&
          Has(place.node->states, "editable"));
}

bool NeedsPointer(ElementAction action) {
  return action == ElementAction::kHover || action == ElementAction::kClick ||
         action == ElementAction::kDoubleClick;
}

bool HasFocus(const PageTree& tree, const NodePlace& place) {
  NodePlace focused = tree.Focused();
  while (focused && focused.node != place.node) {
    focused = tree.ParentOf(focused);
  }
  return static_cast<bool>(focused);
}

std::optional<PointerTarget> TargetOn(const PageTree& tree,
                                      const NodePlace& place) {
  const auto part = PartInView(tree, place);
  if (!part) {
    return std::nullopt;
  }
  return PointerTarget{
      {static_cast<int>(std::floor(part->x + part->width / 2)),
       static_cast<int>(std::floor(part->y + part->height / 2))},
      part->width,
      part->height};
}

}  // namespace t1000
