// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PAGE_ROLES_H_
#define T1000_PAGE_ROLES_H_

#include <string_view>

namespace t1000 {

enum class RoleKind {
  kStructure,  // Only its contents matter, unless it has a name of its own.
  kText,
  kLineBreak,
  kDecoration,  // Not worth telling, and neither are its contents.
  kContainer,   // Gives its contents a meaning: a list, a table.
  kPart,        // One of the equal parts of a container: an item, a cell.
  kPicture,     // Worth telling even if it is empty.
  kHeading,
  kLandmark,
  kFrame,
  kControl,  // Something to act on. Its name says what is inside.
  kField,    // A control with a value, which is all there is inside.
  kChoice,   // A control with a value and a list to choose it from.
  kGauge,    // Shows a value.
};

struct RoleInfo {
  std::string_view word;  // What we call it, mostly as ARIA does.
  RoleKind kind;
};

// |role| is one of Chromium's.
RoleInfo LookUpRole(std::string_view role);

// Something to act on, with or without a value.
bool IsControl(RoleKind kind);

}  // namespace t1000

#endif  // T1000_PAGE_ROLES_H_
