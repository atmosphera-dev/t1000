// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/alloy_page_update.h"

#include <charconv>
#include <string>
#include <utility>
#include <vector>

namespace t1000 {
namespace {

// Reads fields and remembers whether one was missing or of another type.
class Fields {
 public:
  explicit Fields(CefDictionaryValue& values) : values_(values) {}

  bool ok() const { return ok_; }

  // Alloy writes 64-bit numbers as decimal text.
  uint64_t Counter(const char* key) {
    const std::string text = Text(key);
    uint64_t number = 0;
    const char* const end = text.data() + text.size();
    const auto read = std::from_chars(text.data(), end, number);
    Require(!text.empty() && read.ec == std::errc() && read.ptr == end);
    return number;
  }

  std::string Text(const char* key) {
    return Require(values_.GetType(key) == VTYPE_STRING)
               ? values_.GetString(key).ToString()
               : "";
  }

  int Int(const char* key) {
    return Require(values_.GetType(key) == VTYPE_INT) ? values_.GetInt(key) : 0;
  }

  bool Bool(const char* key) {
    return Require(values_.GetType(key) == VTYPE_BOOL) && values_.GetBool(key);
  }

  CefRefPtr<CefDictionaryValue> Dictionary(const char* key) {
    CefRefPtr<CefDictionaryValue> value;
    if (Require(values_.GetType(key) == VTYPE_DICTIONARY)) {
      value = values_.GetDictionary(key);
    }
    return value;
  }

  CefRefPtr<CefListValue> List(const char* key) {
    CefRefPtr<CefListValue> value;
    if (Require(values_.GetType(key) == VTYPE_LIST)) {
      value = values_.GetList(key);
    }
    return value;
  }

  std::vector<std::string> Texts(const char* key) {
    std::vector<std::string> texts;
    const CefRefPtr<CefListValue> list = List(key);
    for (size_t i = 0; list && i < list->GetSize(); ++i) {
      if (!Require(list->GetType(i) == VTYPE_STRING)) {
        return {};
      }
      texts.push_back(list->GetString(i).ToString());
    }
    return texts;
  }

  std::vector<int32_t> Ints(const char* key) {
    std::vector<int32_t> numbers;
    const CefRefPtr<CefListValue> list = List(key);
    for (size_t i = 0; list && i < list->GetSize(); ++i) {
      if (!Require(list->GetType(i) == VTYPE_INT)) {
        return {};
      }
      numbers.push_back(list->GetInt(i));
    }
    return numbers;
  }

 private:
  bool Require(bool condition) {
    ok_ = ok_ && condition;
    return condition;
  }

  CefDictionaryValue& values_;
  bool ok_ = true;
};

// A number arrives as an integer if it has no fraction.
std::optional<double> ReadNumber(CefListValue& list, size_t index) {
  const cef_value_type_t type = list.GetType(index);
  if (type == VTYPE_INT) {
    return list.GetInt(index);
  }
  return type == VTYPE_DOUBLE ? std::optional(list.GetDouble(index))
                              : std::nullopt;
}

std::optional<PageRect> ReadBounds(CefListValue& list) {
  const auto x = ReadNumber(list, 0);
  const auto y = ReadNumber(list, 1);
  const auto width = ReadNumber(list, 2);
  const auto height = ReadNumber(list, 3);
  if (!x || !y || !width || !height) {
    return std::nullopt;
  }
  return PageRect{*x, *y, *width, *height};
}

// Alloy leaves out attributes a node does not have, so none is required. The
// numbers below are those of Chromium's ui/accessibility/ax_enums.mojom.

int IntAttribute(CefDictionaryValue& attributes, const char* key) {
  return attributes.GetType(key) == VTYPE_INT ? attributes.GetInt(key) : 0;
}

bool BoolAttribute(CefDictionaryValue& attributes, const char* key) {
  return attributes.GetType(key) == VTYPE_BOOL && attributes.GetBool(key);
}

NameSource ReadNameSource(int name_from) {
  constexpr int kContents = 4;
  constexpr int kPlaceholder = 6;
  if (name_from == kContents) {
    return NameSource::kContents;
  }
  return name_from == kPlaceholder ? NameSource::kPlaceholder
                                   : NameSource::kOther;
}

Checked ReadChecked(int state) {
  return state >= 1 && state <= 3 ? static_cast<Checked>(state)
                                  : Checked::kNone;
}

Restriction ReadRestriction(int restriction) {
  return restriction == 1 || restriction == 2
             ? static_cast<Restriction>(restriction)
             : Restriction::kNone;
}

// Text inside of something clickable has an action too: to click that.
bool HasOwnClick(int default_action) {
  constexpr int kNone = 0;
  constexpr int kClickAncestor = 4;
  return default_action != kNone && default_action != kClickAncestor;
}

std::optional<ScrollRange> ReadScroll(CefDictionaryValue& attributes,
                                      const std::string& axis) {
  if (!attributes.HasKey(axis) || !attributes.HasKey(axis + "Max")) {
    return std::nullopt;
  }
  return ScrollRange{IntAttribute(attributes, axis.c_str()),
                     IntAttribute(attributes, (axis + "Min").c_str()),
                     IntAttribute(attributes, (axis + "Max").c_str())};
}

void ReadAttributes(CefDictionaryValue& attributes, PageNode& node) {
  constexpr int kInvalidTrue = 2;
  node.name_source = ReadNameSource(IntAttribute(attributes, "nameFrom"));
  if (attributes.GetType("placeholder") == VTYPE_STRING) {
    node.placeholder = attributes.GetString("placeholder").ToString();
  }
  // All others say themselves where they lead, and there are many.
  if (node.role == "link" && node.name.empty() &&
      attributes.GetType("url") == VTYPE_STRING) {
    node.url = attributes.GetString("url").ToString();
  }
  if (attributes.GetType("labelledbyIds") == VTYPE_LIST) {
    const CefRefPtr<CefListValue> ids = attributes.GetList("labelledbyIds");
    for (size_t i = 0; i < ids->GetSize(); ++i) {
      node.labelled_by.push_back(ids->GetInt(i));
    }
  }
  node.checked = ReadChecked(IntAttribute(attributes, "checkedState"));
  node.restriction = ReadRestriction(IntAttribute(attributes, "restriction"));
  node.invalid = IntAttribute(attributes, "invalidState") == kInvalidTrue;
  node.selected = BoolAttribute(attributes, "selected");
  node.clickable = HasOwnClick(IntAttribute(attributes, "defaultActionVerb"));
  node.scrollable = BoolAttribute(attributes, "scrollable");
  node.breaks_line = BoolAttribute(attributes, "isLineBreakingObject");
  node.level = IntAttribute(attributes, "hierarchicalLevel");
  node.scroll_x = ReadScroll(attributes, "scrollX");
  node.scroll_y = ReadScroll(attributes, "scrollY");
  const cef_value_type_t number = attributes.GetType("valueForRange");
  if (number == VTYPE_DOUBLE) {
    node.number = attributes.GetDouble("valueForRange");
  } else if (number == VTYPE_INT) {
    node.number = attributes.GetInt("valueForRange");
  }
}

std::optional<PageNode> ReadNode(CefDictionaryValue& values) {
  Fields fields(values);
  PageNode node;
  node.id = fields.Int("id");
  node.incarnation = fields.Counter("generation");
  node.children = fields.Ints("children");
  node.child_frame = fields.Text("child_tree");
  node.role = fields.Text("role");
  node.name = fields.Text("name");
  node.value = fields.Text("value");
  node.ignored = fields.Bool("ignored");
  node.states = fields.Texts("states");
  node.actions = fields.Texts("actions");
  const bool has_bounds = fields.Bool("bounds_available");
  const CefRefPtr<CefListValue> bounds = fields.List("bounds");
  const CefRefPtr<CefDictionaryValue> attributes =
      fields.Dictionary("attributes");
  if (!fields.ok()) {
    return std::nullopt;
  }
  if (has_bounds) {
    node.bounds = ReadBounds(*bounds);
  }
  ReadAttributes(*attributes, node);
  return node;
}

std::optional<PageFrame> ReadFrame(CefDictionaryValue& values) {
  Fields fields(values);
  PageFrame frame;
  frame.id = fields.Text("id");
  frame.incarnation = fields.Counter("generation");
  frame.parent = fields.Text("parent");
  frame.root = fields.Int("root");
  frame.focus = fields.Int("focus");
  frame.focused_frame = fields.Text("focused_tree");
  frame.loaded = fields.Bool("loaded");
  const CefRefPtr<CefListValue> nodes = fields.List("nodes");
  if (!fields.ok()) {
    return std::nullopt;
  }
  frame.nodes.reserve(nodes->GetSize());
  for (size_t i = 0; i < nodes->GetSize(); ++i) {
    const CefRefPtr<CefDictionaryValue> values_of_node =
        nodes->GetDictionary(i);
    auto node = values_of_node ? ReadNode(*values_of_node) : std::nullopt;
    if (!node) {
      return std::nullopt;
    }
    frame.nodes.push_back(std::move(*node));
  }
  return frame;
}

}  // namespace

std::optional<PageUpdate> ReadPageUpdate(CefDictionaryValue& values) {
  Fields fields(values);
  PageUpdate update;
  update.sequence = fields.Counter("sequence");
  update.document = fields.Counter("document");
  update.geometry = fields.Counter("geometry");
  update.capture_time_us = fields.Counter("capture_us");
  update.complete = fields.Bool("snapshot");
  update.main_frame = fields.Text("root_tree");
  update.focused = fields.Bool("view_focused");
  const CefRefPtr<CefListValue> trees = fields.List("trees");
  // Alloy leaves this out of a complete update.
  if (values.HasKey("removed")) {
    update.removed = fields.Texts("removed");
  }
  if (!fields.ok()) {
    return std::nullopt;
  }
  for (size_t i = 0; i < trees->GetSize(); ++i) {
    const CefRefPtr<CefDictionaryValue> tree = trees->GetDictionary(i);
    auto frame = tree ? ReadFrame(*tree) : std::nullopt;
    if (!frame) {
      return std::nullopt;
    }
    update.frames.push_back(std::move(*frame));
  }
  return update;
}

}  // namespace t1000
