// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/cursor_name.h"

namespace t1000 {

std::string_view CursorName(cef_cursor_type_t type) {
  switch (type) {
    case CT_CROSS:
      return "crosshair";
    case CT_HAND:
      return "pointer";
    case CT_IBEAM:
      return "text";
    case CT_WAIT:
      return "wait";
    case CT_HELP:
      return "help";
    case CT_EASTRESIZE:
      return "e-resize";
    case CT_NORTHRESIZE:
      return "n-resize";
    case CT_NORTHEASTRESIZE:
      return "ne-resize";
    case CT_NORTHWESTRESIZE:
      return "nw-resize";
    case CT_SOUTHRESIZE:
      return "s-resize";
    case CT_SOUTHEASTRESIZE:
      return "se-resize";
    case CT_SOUTHWESTRESIZE:
      return "sw-resize";
    case CT_WESTRESIZE:
      return "w-resize";
    case CT_NORTHSOUTHRESIZE:
      return "ns-resize";
    case CT_EASTWESTRESIZE:
      return "ew-resize";
    case CT_NORTHEASTSOUTHWESTRESIZE:
      return "nesw-resize";
    case CT_NORTHWESTSOUTHEASTRESIZE:
      return "nwse-resize";
    case CT_COLUMNRESIZE:
      return "col-resize";
    case CT_ROWRESIZE:
      return "row-resize";
    case CT_MIDDLEPANNING:
    case CT_EASTPANNING:
    case CT_NORTHPANNING:
    case CT_NORTHEASTPANNING:
    case CT_NORTHWESTPANNING:
    case CT_SOUTHPANNING:
    case CT_SOUTHEASTPANNING:
    case CT_SOUTHWESTPANNING:
    case CT_WESTPANNING:
    case CT_MIDDLE_PANNING_VERTICAL:
    case CT_MIDDLE_PANNING_HORIZONTAL:
      return "all-scroll";
    case CT_MOVE:
    case CT_DND_MOVE:
      return "move";
    case CT_VERTICALTEXT:
      return "vertical-text";
    case CT_CELL:
      return "cell";
    case CT_CONTEXTMENU:
      return "context-menu";
    case CT_ALIAS:
    case CT_DND_LINK:
      return "alias";
    case CT_PROGRESS:
      return "progress";
    case CT_NODROP:
    case CT_DND_NONE:
      return "no-drop";
    case CT_COPY:
    case CT_DND_COPY:
      return "copy";
    case CT_NONE:
      return "none";
    case CT_NOTALLOWED:
      return "not-allowed";
    case CT_ZOOMIN:
      return "zoom-in";
    case CT_ZOOMOUT:
      return "zoom-out";
    case CT_GRAB:
      return "grab";
    case CT_GRABBING:
      return "grabbing";
    case CT_CUSTOM:
      return "custom";
    default:
      return "default";
  }
}

}  // namespace t1000
