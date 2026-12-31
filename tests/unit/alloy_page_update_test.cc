// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/alloy_page_update.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "alloy/abi_check.h"
#include "include/cef_parser.h"

namespace t1000 {
namespace {

// In the form Alloy 0.1.0 uses.
constexpr char kUpdate[] = R"({
  "sequence": "18446744073709551615", "document": "3", "geometry": "4",
  "capture_us": "5", "scale": 1.5, "snapshot": false, "root_tree": "T1",
  "view_focused": true, "events": [], "removed": ["T0"],
  "trees": [{
    "id": "T1", "generation": "6", "parent": "", "focused_tree": "T2",
    "root": 1, "focus": 2, "loaded": true,
    "nodes": [{
      "id": 1, "generation": "7", "role": "rootWebArea", "name": "Page",
      "value": "", "description": "", "child_tree": "", "ignored": false,
      "states": ["focusable"], "actions": [], "children": [2, -3],
      "bounds_available": true, "bounds": [0, 0.5, 800, 600],
      "attributes": {"scrollX": 0, "scrollXMin": 0, "scrollXMax": 0,
                     "scrollY": 10, "scrollYMin": 0, "scrollYMax": 90}
    }, {
      "id": 2, "generation": "8", "role": "slider", "name": "Vol \u05d0",
      "value": "x", "description": "", "child_tree": "", "ignored": false,
      "states": ["focusable", "required"], "actions": ["increment"],
      "children": [], "bounds_available": false, "bounds": [0, 0, 0, 0],
      "attributes": {"valueForRange": 3.5, "restriction": 2, "nameFrom": 6,
                     "placeholder": "hint", "labelledbyIds": [5, 6],
                     "checkedState": 3, "invalidState": 2, "selected": true,
                     "defaultActionVerb": 3, "scrollable": true,
                     "isLineBreakingObject": true, "hierarchicalLevel": 2}
    }, {
      "id": -3, "generation": "9", "role": "iframe", "name": "", "value": "",
      "description": "", "child_tree": "T2", "ignored": true, "states": [],
      "actions": [], "children": [], "bounds_available": false,
      "bounds": [0, 0, 0, 0], "attributes": {"valueForRange": 3}
    }]
  }]
})";

std::optional<PageUpdate> Read(const std::string& json) {
  // Alloy wants this before anything else.
  EXPECT_TRUE(CheckAlloyAbi().matches);
  const CefRefPtr<CefValue> value = CefParseJSON(json, JSON_PARSER_RFC);
  if (!value || value->GetType() != VTYPE_DICTIONARY) {
    ADD_FAILURE() << "bad JSON in the test: " << json;
    return std::nullopt;
  }
  return ReadPageUpdate(*value->GetDictionary());
}

// The update above with one piece of its text replaced.
std::optional<PageUpdate> ReadWith(const std::string& from,
                                   const std::string& to) {
  std::string json = kUpdate;
  const size_t at = json.find(from);
  if (at == std::string::npos) {
    ADD_FAILURE() << "not in the update: " << from;
    return std::nullopt;
  }
  return Read(json.replace(at, from.size(), to));
}

TEST(AlloyPageUpdateTest, KnowsWhereALinkWithoutANameLeads) {
  const std::string slider = R"("role": "slider", "name": "Vol \u05d0")";
  const std::string hint = R"("placeholder": "hint")";
  const auto url_of = [&](const std::string& role) -> std::string {
    std::string json = kUpdate;
    json.replace(json.find(slider), slider.size(), role);
    json.replace(json.find(hint), hint.size(), R"("url": "https://a.b/c")");
    const auto update = Read(json);
    return update ? update->frames.at(0).nodes.at(1).url : "no update";
  };
  EXPECT_EQ(url_of(R"("role": "link", "name": "")"), "https://a.b/c");
  EXPECT_EQ(url_of(R"("role": "link", "name": "C")"), "");
  EXPECT_EQ(url_of(R"("role": "image", "name": "")"), "");
}

TEST(AlloyPageUpdateTest, ReadsTheUpdateAndItsFrames) {
  const auto update = Read(kUpdate);
  ASSERT_TRUE(update);
  EXPECT_EQ(update->sequence, 18446744073709551615u);
  EXPECT_EQ(update->document, 3u);
  EXPECT_EQ(update->geometry, 4u);
  EXPECT_FALSE(update->complete);
  EXPECT_EQ(update->main_frame, "T1");
  EXPECT_TRUE(update->focused);
  EXPECT_EQ(update->removed, std::vector<std::string>{"T0"});
  ASSERT_EQ(update->frames.size(), 1u);
  const PageFrame& frame = update->frames[0];
  EXPECT_EQ(frame.id, "T1");
  EXPECT_EQ(frame.incarnation, 6u);
  EXPECT_EQ(frame.parent, "");
  EXPECT_EQ(frame.focused_frame, "T2");
  EXPECT_EQ(frame.root, 1);
  EXPECT_EQ(frame.focus, 2);
  EXPECT_TRUE(frame.loaded);
  EXPECT_EQ(frame.nodes.size(), 3u);
}

TEST(AlloyPageUpdateTest, ReadsNodes) {
  const auto update = Read(kUpdate);
  ASSERT_TRUE(update);
  const PageNode& root = update->frames.at(0).nodes.at(0);
  EXPECT_EQ(root.children, (std::vector<int32_t>{2, -3}));
  ASSERT_TRUE(root.bounds);
  EXPECT_EQ(root.bounds->y, 0.5);
  EXPECT_EQ(root.bounds->width, 800);
  ASSERT_TRUE(root.scroll_y);
  EXPECT_EQ(root.scroll_y->position, 10);
  EXPECT_EQ(root.scroll_y->max, 90);
  EXPECT_EQ(root.checked, Checked::kNone);
  EXPECT_FALSE(root.number);
  const PageNode& slider = update->frames[0].nodes.at(1);
  EXPECT_EQ(slider.id, 2);
  EXPECT_EQ(slider.incarnation, 8u);
  EXPECT_EQ(slider.role, "slider");
  EXPECT_EQ(slider.name, "Vol \u05d0");
  EXPECT_EQ(slider.name_source, NameSource::kPlaceholder);
  EXPECT_EQ(slider.placeholder, "hint");
  EXPECT_EQ(slider.value, "x");
  EXPECT_EQ(slider.number, 3.5);
  EXPECT_EQ(slider.labelled_by, (std::vector<int32_t>{5, 6}));
  EXPECT_EQ(slider.states, (std::vector<std::string>{"focusable", "required"}));
  EXPECT_EQ(slider.actions, std::vector<std::string>{"increment"});
  EXPECT_EQ(slider.checked, Checked::kMixed);
  EXPECT_EQ(slider.restriction, Restriction::kDisabled);
  EXPECT_TRUE(slider.invalid);
  EXPECT_TRUE(slider.selected);
  EXPECT_TRUE(slider.clickable);
  EXPECT_TRUE(slider.scrollable);
  EXPECT_TRUE(slider.breaks_line);
  EXPECT_EQ(slider.level, 2);
  EXPECT_FALSE(slider.bounds);
  const PageNode& frame = update->frames[0].nodes.at(2);
  EXPECT_EQ(frame.child_frame, "T2");
  EXPECT_TRUE(frame.ignored);
  EXPECT_EQ(frame.number, 3);
}

TEST(AlloyPageUpdateTest, ACompleteUpdateHasNoRemovedFrames) {
  std::string json = kUpdate;
  for (const auto& [from, to] :
       {std::pair<std::string, std::string>(R"("removed": ["T0"],)", ""),
        {R"("snapshot": false)", R"("snapshot": true)"}}) {
    ASSERT_NE(json.find(from), std::string::npos);
    json.replace(json.find(from), from.size(), to);
  }
  const auto update = Read(json);
  ASSERT_TRUE(update);
  EXPECT_TRUE(update->complete);
  EXPECT_TRUE(update->removed.empty());
}

TEST(AlloyPageUpdateTest, TextInsideOfAButtonIsNotClickableItself) {
  const auto update =
      ReadWith(R"("defaultActionVerb": 3)", R"("defaultActionVerb": 4)");
  ASSERT_TRUE(update);
  EXPECT_FALSE(update->frames.at(0).nodes.at(1).clickable);
}

TEST(AlloyPageUpdateTest, RefusesWhatIsMissingOrOfAnotherType) {
  EXPECT_FALSE(Read("{}"));
  EXPECT_FALSE(ReadWith(R"("document": "3",)", ""));
  EXPECT_FALSE(ReadWith(R"("document": "3")", R"("document": 3)"));
  EXPECT_FALSE(ReadWith(R"("document": "3")", R"("document": "3x")"));
  EXPECT_FALSE(ReadWith(R"("document": "3")", R"("document": "")"));
  EXPECT_FALSE(ReadWith(R"("document": "3")", R"("document": "-3")"));
  EXPECT_FALSE(ReadWith(R"("removed": ["T0"])", R"("removed": [1])"));
  EXPECT_FALSE(ReadWith(R"("loaded": true,)", ""));
  EXPECT_FALSE(ReadWith(R"("role": "slider")", R"("role": 1)"));
  EXPECT_FALSE(ReadWith(R"("children": [2, -3])", R"("children": ["2"])"));
  EXPECT_FALSE(ReadWith(R"("trees": [{)", R"("trees": [7, {)"));
  EXPECT_FALSE(ReadWith(R"("nodes": [{)", R"("nodes": [7, {)"));
}

}  // namespace
}  // namespace t1000
