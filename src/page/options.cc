// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/options.h"

#include <algorithm>
#include <cstddef>

#include "page/roles.h"
#include "page/text.h"

namespace t1000 {
namespace {

// So many are told, and so much of each.
constexpr size_t kMostTold = 20;
constexpr size_t kLongName = 100;

std::string Shortened(const std::string& name) {
  const std::string_view start = FirstCharacters(name, kLongName);
  return start.size() == name.size() ? name : std::string(start) + "...";
}

}  // namespace

bool IsChoice(const NodePlace& place) {
  const RoleInfo role = LookUpRole(place.node->role);
  const std::vector<std::string>& states = place.node->states;
  return (role.kind == RoleKind::kChoice || role.word == "listbox") &&
         std::find(states.begin(), states.end(), "editable") == states.end();
}

bool TakesSeveral(const NodePlace& choice) {
  const std::vector<std::string>& states = choice.node->states;
  return std::find(states.begin(), states.end(), "multiselectable") !=
         states.end();
}

std::vector<NodePlace> OptionsOf(const PageTree& tree,
                                 const NodePlace& choice) {
  std::vector<NodePlace> options;
  std::vector<NodePlace> left = {choice};  // The next one is the last.
  while (!left.empty()) {
    const NodePlace place = left.back();
    left.pop_back();
    if (LookUpRole(place.node->role).word == "option") {
      if (!place.node->ignored) {
        options.push_back(place);
      }
      continue;
    }
    const std::vector<NodePlace> inside = tree.ChildrenOf(place);
    left.insert(left.end(), inside.rbegin(), inside.rend());
  }
  return options;
}

bool CanChoose(const std::vector<NodePlace>& options) {
  return std::any_of(options.begin(), options.end(), [](const auto& option) {
    return option.node->restriction != Restriction::kDisabled;
  });
}

NodePlace OptionThatReads(const std::vector<NodePlace>& options,
                          const std::string& text) {
  const std::string wanted = Squeeze(text);
  NodePlace found;
  for (const NodePlace& option : options) {
    if (Squeeze(option.node->name) != wanted) {
      continue;
    }
    if (option.node->restriction != Restriction::kDisabled) {
      return option;
    }
    if (!found) {
      found = option;
    }
  }
  return found;
}

std::string DescribeOptions(const std::vector<NodePlace>& options,
                            const std::string& wanted) {
  std::string told =
      "There is no option " + Quote(Shortened(Squeeze(wanted))) + " in it.";
  if (options.empty()) {
    return told + " It has none now; it may have to be opened first.";
  }
  const size_t count = std::min(options.size(), kMostTold);
  told += count < options.size()
              ? " The first " + std::to_string(count) + " of " +
                    std::to_string(options.size()) + " are: "
              : " It has: ";
  for (size_t i = 0; i < count; ++i) {
    told +=
        (i == 0 ? "" : ", ") + Quote(Shortened(Squeeze(options[i].node->name)));
  }
  return told + ".";
}

}  // namespace t1000
