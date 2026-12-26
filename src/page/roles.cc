// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/roles.h"

#include <unordered_map>

namespace t1000 {

RoleInfo LookUpRole(std::string_view role) {
  using enum RoleKind;
  // Whatever is not here is structure.
  static const std::unordered_map<std::string_view, RoleInfo> kRoles = {
      {"staticText", {"text", kText}},
      {"lineBreak", {"text", kLineBreak}},
      {"inlineTextBox", {"text", kDecoration}},
      {"listMarker", {"marker", kDecoration}},
      {"splitter", {"separator", kDecoration}},
      {"menuItemSeparator", {"separator", kDecoration}},

      {"alert", {"alert", kContainer}},
      {"alertDialog", {"alertdialog", kContainer}},
      {"application", {"application", kContainer}},
      {"article", {"article", kContainer}},
      {"blockquote", {"blockquote", kContainer}},
      {"descriptionList", {"list", kContainer}},
      {"dialog", {"dialog", kContainer}},
      {"feed", {"feed", kContainer}},
      {"grid", {"grid", kContainer}},
      {"list", {"list", kContainer}},
      {"listGrid", {"grid", kContainer}},
      {"log", {"log", kContainer}},
      {"menu", {"menu", kContainer}},
      {"menuBar", {"menubar", kContainer}},
      {"menuListPopup", {"listbox", kStructure}},
      {"radioGroup", {"radiogroup", kContainer}},
      {"row", {"row", kContainer}},
      {"status", {"status", kContainer}},
      {"tabList", {"tablist", kContainer}},
      {"tabPanel", {"tabpanel", kContainer}},
      {"table", {"table", kContainer}},
      {"timer", {"timer", kContainer}},
      {"toolbar", {"toolbar", kContainer}},
      {"tooltip", {"tooltip", kContainer}},
      {"tree", {"tree", kContainer}},
      {"treeGrid", {"treegrid", kContainer}},

      {"cell", {"cell", kPart}},
      {"columnHeader", {"columnheader", kPart}},
      {"definition", {"definition", kPart}},
      {"gridCell", {"cell", kPart}},
      {"listItem", {"listitem", kPart}},
      {"rowHeader", {"rowheader", kPart}},
      {"term", {"term", kPart}},

      {"audio", {"audio", kPicture}},
      {"canvas", {"canvas", kPicture}},
      {"embeddedObject", {"object", kPicture}},
      {"pluginObject", {"object", kPicture}},
      {"video", {"video", kPicture}},

      {"figure", {"figure", kStructure}},
      {"group", {"group", kStructure}},
      {"image", {"img", kStructure}},
      {"svgRoot", {"img", kStructure}},

      {"heading", {"heading", kHeading}},

      {"banner", {"banner", kLandmark}},
      {"complementary", {"complementary", kLandmark}},
      {"contentInfo", {"contentinfo", kLandmark}},
      {"footer", {"contentinfo", kLandmark}},
      {"form", {"form", kLandmark}},
      {"header", {"banner", kLandmark}},
      {"main", {"main", kLandmark}},
      {"navigation", {"navigation", kLandmark}},
      {"region", {"region", kLandmark}},
      {"search", {"search", kLandmark}},

      {"iframe", {"iframe", kFrame}},
      {"iframePresentational", {"iframe", kFrame}},

      {"button", {"button", kControl}},
      {"checkBox", {"checkbox", kControl}},
      {"disclosureTriangle", {"button", kControl}},
      {"disclosureTriangleGrouped", {"button", kControl}},
      {"link", {"link", kControl}},
      {"listBox", {"listbox", kControl}},
      {"listBoxOption", {"option", kControl}},
      {"menuItem", {"menuitem", kControl}},
      {"menuItemCheckBox", {"menuitemcheckbox", kControl}},
      {"menuItemRadio", {"menuitemradio", kControl}},
      {"menuListOption", {"option", kControl}},
      {"popUpButton", {"button", kControl}},
      {"radioButton", {"radio", kControl}},
      {"switch", {"switch", kControl}},
      {"tab", {"tab", kControl}},
      {"toggleButton", {"button", kControl}},
      {"treeItem", {"treeitem", kControl}},

      {"colorWell", {"color", kField}},
      {"comboBoxGrouping", {"combobox", kChoice}},
      {"comboBoxMenuButton", {"combobox", kChoice}},
      {"comboBoxSelect", {"combobox", kChoice}},
      {"date", {"date", kField}},
      {"dateTime", {"datetime", kField}},
      {"inputTime", {"time", kField}},
      {"meter", {"meter", kGauge}},
      {"progressIndicator", {"progressbar", kGauge}},
      {"scrollBar", {"scrollbar", kField}},
      {"searchBox", {"searchbox", kField}},
      {"slider", {"slider", kField}},
      {"spinButton", {"spinbutton", kField}},
      {"textField", {"textbox", kField}},
      {"textFieldWithComboBox", {"combobox", kField}},
  };
  const auto found = kRoles.find(role);
  return found == kRoles.end() ? RoleInfo{"generic", kStructure}
                               : found->second;
}

bool IsControl(RoleKind kind) {
  return kind == RoleKind::kControl || kind == RoleKind::kField ||
         kind == RoleKind::kChoice;
}

}  // namespace t1000
