// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/snapshot.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "page/roles.h"
#include "page/text.h"

namespace t1000 {
namespace {

// Longer ones are cut, except those of the element that was asked for.
constexpr size_t kLongName = 300;
constexpr size_t kLongValue = 1000;
// Of the end of an address.
constexpr size_t kLongAddress = 30;
// Of the text that stands for an element without a name in a flat list.
constexpr size_t kLongHint = 100;
// Pages can nest their elements as deep as they like, but our stack ends.
constexpr int kDeepest = 1000;

// A line to be, with the lines below it.
struct Item {
  // Text:
  bool is_text = false;
  bool open = false;      // More text on the same line may follow.
  bool verbatim = false;  // Its white space matters.
  std::string text;       // Of an element: the only text inside of it.

  // An element:
  NodePlace place;
  RoleInfo role{"", RoleKind::kStructure};
  std::string name;
  std::optional<std::string> value;
  std::vector<std::string> states;
  bool wants_ref = false;
  bool acts = false;        // One can act on it or scroll it.
  bool holds_acts = false;  // And on something inside of it.
  std::vector<Item> inside;
};

using Items = std::vector<Item>;

bool Has(const std::vector<std::string>& list, std::string_view word) {
  return std::find(list.begin(), list.end(), word) != list.end();
}

// Text after this is on another line.
void EndLine(Items& items) {
  if (!items.empty()) {
    items.back().open = false;
  }
}

Item TextItem(std::string text) {
  Item item;
  item.is_text = true;
  item.text = std::move(text);
  return item;
}

void AddText(Items& items, std::string_view text) {
  if (text.find('\n') == std::string_view::npos) {
    if (!items.empty() && items.back().is_text && items.back().open) {
      items.back().text += text;
    } else {
      items.push_back(TextItem(std::string(text)));
      items.back().open = true;
    }
    return;
  }
  // Only text that keeps its line breaks on the page still has them.
  EndLine(items);
  while (!text.empty()) {
    const size_t end = std::min(text.find('\n'), text.size());
    items.push_back(TextItem(std::string(text.substr(0, end))));
    items.back().verbatim = true;
    text.remove_prefix(std::min(end + 1, text.size()));
  }
}

// The text without control characters and the space at its end.
std::string TidyLine(std::string_view line) {
  std::string tidy;
  const size_t indent = std::min(line.find_first_not_of(" \t"), line.size());
  for (const char byte : line.substr(0, indent)) {
    tidy += byte == '\t' ? "  " : " ";
  }
  const std::string rest = Squeeze(line);
  return rest.empty() ? "" : tidy + rest;
}

// Marks that only separate the things around them.
bool IsJustSeparators(std::string_view text) {
  constexpr std::string_view kSeparators[] = {
      " ",      "|",      "(",      ")",      "[",      "]",      ",",
      ".",      ";",      ":",      "/",      "-",      "\u00b7", "\u2022",
      "\u2013", "\u2014", "\u00ab", "\u00bb", "\u2039", "\u203a"};
  while (!text.empty()) {
    const auto* const found = std::find_if(
        std::begin(kSeparators), std::end(kSeparators),
        [&](std::string_view mark) { return text.starts_with(mark); });
    if (found == std::end(kSeparators)) {
      return false;
    }
    text.remove_prefix(found->size());
  }
  return true;
}

// Completes the text among |items| and drops what is empty, or just separates
// one element from the next.
void TidyTexts(Items& items) {
  const bool has_elements =
      std::any_of(items.begin(), items.end(),
                  [](const Item& item) { return !item.is_text; });
  for (Item& item : items) {
    if (item.is_text) {
      item.text = item.verbatim ? TidyLine(item.text) : Squeeze(item.text);
    }
  }
  std::erase_if(items, [&](const Item& item) {
    return item.is_text &&
           (item.text.empty() ||
            (has_elements && !item.verbatim && IsJustSeparators(item.text)));
  });
}

// There is nothing to tell what it is.
bool IsEmptyBox(const Item& item) {
  return item.role.kind == RoleKind::kStructure && item.name.empty() &&
         item.text.empty() && item.inside.empty() && !item.acts &&
         !item.place.node->scrollable;
}

// Its line would only say that it is a |word|, and perhaps its text.
bool IsBareBeside(const Item& item, std::string_view word) {
  return item.role.word == word && item.name.empty() && !item.value &&
         item.states.empty() && !item.wants_ref;
}

bool IsBare(const Item& item, std::string_view word) {
  return IsBareBeside(item, word) && item.text.empty();
}

bool HasHeaderCells(const Items& rows) {
  return std::any_of(rows.begin(), rows.end(), [](const Item& row) {
    return row.role.word == "columnheader" || row.role.word == "rowheader" ||
           ((row.role.word == "row" || row.role.word == "generic") &&
            HasHeaderCells(row.inside));
  });
}

// Of a row in a table without headers, where nobody can tell what the place of
// a cell means: leaves out what says nothing.
void TidyRow(Item& row) {
  const auto is_empty = [](const Item& cell) {
    return IsBare(cell, "cell") && cell.inside.empty();
  };
  Items& cells = row.inside;
  const auto filled = std::ranges::count_if(cells, std::not_fn(is_empty));
  if (filled <= 1) {
    std::erase_if(cells, is_empty);
  }
  Items left;
  for (Item& cell : cells) {
    // Alone in its row, it needs no line for its text either.
    if (filled <= 1 && !cell.text.empty() && !cell.inside.empty() &&
        IsBareBeside(cell, "cell")) {
      cell.inside.insert(cell.inside.begin(), TextItem(std::move(cell.text)));
      cell.text.clear();
    }
    if (IsBare(cell, "cell") && !cell.inside.empty()) {
      std::move(cell.inside.begin(), cell.inside.end(),
                std::back_inserter(left));
    } else {
      left.push_back(std::move(cell));
    }
  }
  cells = std::move(left);
}

// The text at the start of an item, a cell or a row has its place behind the
// role, as if it were all there is.
void PullTextUp(Item& item) {
  if ((IsBare(item, "listitem") || IsBare(item, "cell") ||
       IsBare(item, "row")) &&
      !item.inside.empty() && item.inside[0].is_text) {
    item.text = std::move(item.inside[0].text);
    item.inside.erase(item.inside.begin());
  }
}

// Whether |item| is a list, a row or a table around just one other element,
// which can stand for it. Not around a cell or an item: that needs its own
// around it to be understood.
bool HoldsJustOne(const Item& item) {
  return (IsBare(item, "list") || IsBare(item, "row") ||
          IsBare(item, "table")) &&
         item.inside.size() == 1 && !item.inside[0].is_text &&
         item.inside[0].role.kind != RoleKind::kPart;
}

// Whether |item| is a list whose items all say that they are some. Then it need
// not say it as well, unless another list is right before it, in |before|.
bool IsNeedlessList(const Item& item, const Items& before) {
  const auto is_item = [](const Item& one) {
    return one.role.word == "listitem";
  };
  return IsBare(item, "list") && !item.inside.empty() &&
         std::ranges::all_of(item.inside, is_item) &&
         (before.empty() || !is_item(before.back()));
}

// Lines of tables that say nothing are often most of a page that uses them for
// its layout.
void TidyTable(Item& table) {
  if (HasHeaderCells(table.inside)) {
    return;
  }
  for (Item& row : table.inside) {
    if (!IsBare(row, "row")) {
      continue;
    }
    TidyRow(row);
    if (HoldsJustOne(row)) {
      Item only = std::move(row.inside[0]);
      row = std::move(only);
    }
    PullTextUp(row);
  }
  std::erase_if(table.inside, [](const Item& row) {
    return IsBare(row, "row") && row.inside.empty();
  });
}

// Puts texts on one line if there is nothing else.
void JoinLines(Items& items) {
  if (items.empty() ||
      !std::all_of(items.begin(), items.end(),
                   [](const Item& item) { return item.is_text; })) {
    return;
  }
  for (size_t i = 1; i < items.size(); ++i) {
    items[0].text += " " + items[i].text;
  }
  items.resize(1);
}

// What is left to tell about the contents of a control whose name is |name|:
// text that is not in the name, and other controls with the groups they are in.
Items LeftToTell(Items items, const std::string& name) {
  Items left;
  for (Item& item : items) {
    if (item.is_text) {
      if (!HasWords(name, Squeeze(item.text))) {
        left.push_back(std::move(item));
      }
      continue;
    }
    if (IsEmptyBox(item)) {
      continue;
    }
    if (item.acts || (item.holds_acts && !item.name.empty())) {
      left.push_back(std::move(item));
      continue;
    }
    for (std::string* const text : {&item.name, &item.text}) {
      if (!HasWords(name, Squeeze(*text))) {
        left.push_back(TextItem(std::move(*text)));
      }
    }
    Items inside = LeftToTell(std::move(item.inside), name);
    std::move(inside.begin(), inside.end(), std::back_inserter(left));
  }
  return left;
}

size_t CountOptions(const Items& items) {
  size_t count = 0;
  for (const Item& item : items) {
    count += item.role.word == "option";
    count += CountOptions(item.inside);
  }
  return count;
}

std::string JoinTexts(const Item& item) {
  std::string joined = item.text;
  for (const Item& inside : item.inside) {
    for (const std::string& text : {inside.name, JoinTexts(inside)}) {
      if (!text.empty()) {
        joined += (joined.empty() ? "" : " ") + text;
      }
    }
  }
  return joined;
}

bool HasValue(RoleKind kind) {
  return kind == RoleKind::kField || kind == RoleKind::kChoice ||
         kind == RoleKind::kGauge;
}

// Its name or value has no place on a line of a page.
bool IsTooLong(const Item& item) {
  const auto is_longer = [](const std::string& text, size_t limit) {
    return FirstCharacters(text, limit).size() < text.size();
  };
  return is_longer(item.name, kLongName) ||
         (item.value && is_longer(*item.value, kLongValue));
}

bool NeedsRef(const Item& item) {
  return item.wants_ref || (!item.is_text && IsTooLong(item));
}

// Builds the lines of a page, from the inside out.
class Teller {
 public:
  // |asked| is told in full, whatever it is.
  Teller(const PageTree& tree, const NodePlace& asked)
      : tree_(tree), asked_(asked), focused_(tree.Focused()) {}

  // How many elements are nested too deep to be told.
  size_t too_deep() const { return too_deep_; }

  Items TellPage(const NodePlace& root) {
    Items items;
    AddInside(root, 0, items);
    TidyTexts(items);
    return items;
  }

  Items TellElement(const NodePlace& place) {
    Items items;
    Add(place, 0, items);
    TidyTexts(items);
    return items;
  }

 private:
  void AddInside(const NodePlace& place, int depth, Items& items) {
    if (depth >= kDeepest) {
      too_deep_ += place.node->children.size();
      return;
    }
    const bool in_label = EnterLabel(place);
    for (const NodePlace& child : tree_.ChildrenOf(place)) {
      Add(child, depth + 1, items);
    }
    if (in_label) {
      label_ = nullptr;
    }
  }

  void Add(const NodePlace& place, int depth, Items& items) {
    const PageNode& node = *place.node;
    const RoleInfo role = LookUp(node);
    if (node.ignored) {
      return AddContents(place, depth, items);
    }
    switch (role.kind) {
      case RoleKind::kDecoration:
        return;
      case RoleKind::kLineBreak:
        return AddText(items, " ");
      case RoleKind::kText:
        if (!label_ || !label_->Covers(node.name)) {
          AddText(items, node.name);
        }
        return;
      case RoleKind::kFrame:
        return AddFrame(place, depth, items);
      default:
        break;
    }
    Item item = Describe(place, role);
    if (role.kind == RoleKind::kStructure && item.name.empty() && !item.acts &&
        !IsAsked(place)) {
      return AddContents(place, depth, items);
    }
    if (role.kind != RoleKind::kField && role.kind != RoleKind::kGauge) {
      AddInside(place, depth, item.inside);
    }
    Finish(std::move(item), node.breaks_line, items);
  }

  // Just what is inside of something that is not worth a line.
  void AddContents(const NodePlace& place, int depth, Items& items) {
    if (place.node->breaks_line) {
      EndLine(items);
    }
    AddInside(place, depth, items);
    if (place.node->breaks_line) {
      EndLine(items);
    }
  }

  // Editable parts of a page have no role of their own.
  static RoleInfo LookUp(const PageNode& node) {
    const RoleInfo role = LookUpRole(node.role);
    if (Has(node.states, "richlyEditable") && Has(node.states, "focusable") &&
        (role.kind == RoleKind::kStructure || role.kind == RoleKind::kField)) {
      return {"textbox", RoleKind::kContainer};
    }
    // Without a name, these are just boxes.
    if ((role.word == "form" || role.word == "region") && node.name.empty()) {
      return {"generic", RoleKind::kStructure};
    }
    return role;
  }

  bool IsAsked(const NodePlace& place) const {
    return asked_.node == place.node;
  }

  Item Describe(const NodePlace& place, const RoleInfo& role) const {
    const PageNode& node = *place.node;
    Item item;
    item.place = place;
    item.role = role;
    // Otherwise the contents tell the same.
    if (node.name_source != NameSource::kContents || IsControl(role.kind) ||
        role.kind == RoleKind::kHeading) {
      item.name = Squeeze(node.name);
    }
    if (HasValue(role.kind)) {
      item.value = node.value;
      if (node.value.empty() && node.number) {
        item.value = FormatNumber(*node.number);
      }
    }
    item.acts = IsControl(role.kind) || Has(node.states, "focusable") ||
                node.clickable || node.scrollable;
    item.wants_ref = item.acts || role.kind == RoleKind::kHeading ||
                     role.kind == RoleKind::kLandmark;
    item.states = DescribeStates(place, role);
    return item;
  }

  std::vector<std::string> DescribeStates(const NodePlace& place,
                                          const RoleInfo& role) const {
    const PageNode& node = *place.node;
    std::vector<std::string> states;
    const auto add = [&states](bool condition, std::string_view state) {
      if (condition) {
        states.emplace_back(state);
      }
    };
    if (role.kind == RoleKind::kHeading && node.level > 0) {
      states.push_back("level=" + std::to_string(node.level));
    }
    add(node.restriction == Restriction::kDisabled, "disabled");
    add(node.checked == Checked::kTrue,
        node.role == "toggleButton" ? "pressed" : "checked");
    add(node.checked == Checked::kMixed, "mixed");
    add(Has(node.states, "expanded"), "expanded");
    add(Has(node.states, "collapsed"), "collapsed");
    add(node.selected, "selected");
    add(Has(node.states, "required"), "required");
    add(node.invalid, "invalid");
    add(node.restriction == Restriction::kReadOnly && HasValue(role.kind),
        "read-only");
    add(focused_.node == place.node, "focused");
    add(node.scrollable, "scrollable");
    if (node.value.empty() && !node.placeholder.empty() &&
        node.name_source != NameSource::kPlaceholder &&
        node.placeholder != node.name) {
      states.push_back("placeholder=" + Quote(node.placeholder));
    }
    if (const std::string end = EndOfAddress(node.url); !end.empty()) {
      const std::string_view start = FirstCharacters(end, kLongAddress);
      states.push_back("to=" + Quote(start.size() == end.size()
                                         ? end
                                         : std::string(start) + "..."));
    }
    return states;
  }

  void AddFrame(const NodePlace& place, int depth, Items& items) {
    Item item = Describe(place, {"iframe", RoleKind::kFrame});
    const PageFrame* const shown = tree_.FindFrame(place.node->child_frame);
    if (shown) {
      // Scrolling is something the page inside does.
      const NodePlace root = tree_.Find(shown->id, shown->root);
      Item inner = Describe(root, item.role);
      if (item.name.empty()) {
        item.name = std::move(inner.name);
      }
      if (root.node->scrollable) {
        item.place = root;
        item.acts = item.wants_ref = true;
        item.states = std::move(inner.states);
      }
      AddInside(root, depth, item.inside);
    } else if (!place.node->child_frame.empty() && HasArea(*place.node)) {
      item.states.push_back("not loaded");
    }
    Finish(std::move(item), true, items);
  }

  static bool HasArea(const PageNode& node) {
    return !node.bounds || (node.bounds->width > 1 && node.bounds->height > 1);
  }

  // Decides what is left of |item| now that its contents are known, and adds
  // it to |items|.
  void Finish(Item item, bool breaks_line, Items& items) {
    for (const Item& inside : item.inside) {
      item.holds_acts |= inside.acts || inside.holds_acts;
    }
    const RoleKind kind = item.role.kind;
    const bool asked = IsAsked(item.place);
    const bool scrolls = item.place.node->scrollable;
    // Pages listen for clicks on boxes around whole parts of themselves, or let
    // them take the focus. What matters is inside then.
    if (kind == RoleKind::kStructure && item.name.empty() && !scrolls &&
        item.holds_acts && !asked) {
      if (breaks_line) {
        EndLine(items);
      }
      std::move(item.inside.begin(), item.inside.end(),
                std::back_inserter(items));
      if (breaks_line) {
        EndLine(items);
      }
      return;
    }
    TidyTexts(item.inside);
    if (kind == RoleKind::kChoice && Has(item.states, "collapsed") && !asked) {
      const size_t options = CountOptions(item.inside);
      if (options > 0) {
        item.states.push_back(std::to_string(options) + " options");
        item.inside.clear();
      }
    }
    if (kind == RoleKind::kHeading && HoldsElement(item) &&
        item.place.node->name_source == NameSource::kContents) {
      item.name.clear();
    } else if (IsControl(kind) || kind == RoleKind::kHeading) {
      item.inside = LeftToTell(std::move(item.inside), item.name);
      if (item.value) {
        item.inside = LeftToTell(std::move(item.inside), Squeeze(*item.value));
      }
      JoinLines(item.inside);
    }
    if (item.role.word == "table") {
      TidyTable(item);
    }
    // The text of a frame would read like its name there.
    if (item.inside.size() == 1 && item.inside[0].is_text &&
        kind != RoleKind::kFrame) {
      item.text = std::move(item.inside[0].text);
      item.inside.clear();
    }
    if ((IsNeedless(item) ||
         (IsEmptyBox(item) && !item.place.node->clickable)) &&
        !asked) {
      return;
    }
    // A list is made of items and a row of cells, so there is no need to say it
    // of those that are just one other thing.
    if ((item.role.word == "listitem" || item.role.word == "cell") &&
        item.inside.size() == 1 && item.name.empty() && item.states.empty() &&
        (!item.acts || item.inside[0].acts) && !asked) {
      Item only = std::move(item.inside[0]);
      item = std::move(only);
    }
    if (HoldsJustOne(item) && !asked && item.role.word != "row") {
      Item only = std::move(item.inside[0]);
      item = std::move(only);
    }
    if (item.role.word != "row") {  // Its table does that.
      PullTextUp(item);
    }
    if (IsNeedlessList(item, items) && !asked) {
      std::move(item.inside.begin(), item.inside.end(),
                std::back_inserter(items));
      return;
    }
    items.push_back(std::move(item));
  }

  static bool HoldsElement(const Item& item) {
    return std::any_of(item.inside.begin(), item.inside.end(),
                       [](const Item& inside) { return !inside.is_text; });
  }

  // Nothing is lost without it. But an empty cell keeps the others in place.
  static bool IsNeedless(const Item& item) {
    return item.name.empty() && item.text.empty() && item.inside.empty() &&
           !item.acts && !item.value && item.states.empty() &&
           item.role.kind != RoleKind::kPicture &&
           (item.role.kind != RoleKind::kPart || item.role.word == "listitem");
  }

  // The names of the elements that a node is the label of.
  struct Label {
    std::vector<std::string> names;

    bool Covers(std::string_view text) const {
      const std::string squeezed = Squeeze(text);
      return std::any_of(
          names.begin(), names.end(),
          [&](const std::string& name) { return HasWords(name, squeezed); });
    }
  };

  // Text in a label is told as the name of what it labels. True if |place| is a
  // label and not inside of another one.
  bool EnterLabel(const NodePlace& place) {
    const auto [labels, added] = labels_.try_emplace(place.frame);
    if (added) {
      for (const PageNode& node : place.frame->nodes) {
        for (const int32_t label : node.labelled_by) {
          if (!node.ignored) {
            labels->second[label].names.push_back(Squeeze(node.name));
          }
        }
      }
    }
    const auto found = labels->second.find(place.node->id);
    if (label_ || found == labels->second.end()) {
      return false;
    }
    label_ = &found->second;
    return true;
  }

  const PageTree& tree_;
  const NodePlace asked_;
  const NodePlace focused_;
  size_t too_deep_ = 0;
  std::map<const PageFrame*, std::map<int32_t, Label>> labels_;
  const Label* label_ = nullptr;  // The one we are in.
};

// Turns items into lines.
class Writer {
 public:
  Writer(const PageTree& tree,
         const SnapshotOptions& options,
         const NodePlace& asked,
         ElementRefs& refs)
      : tree_(tree), options_(options), asked_(asked), refs_(refs) {}

  void Write(const Items& items, size_t depth = 0) {
    if (options_.max_depth > 0 && depth >= options_.max_depth) {
      below_depth_ += Count(items);
      return;
    }
    for (const Item& item : items) {
      if (!options_.interactive_only) {
        WriteLine(depth, item);
      } else if (item.acts) {
        WriteLine(0, item);
      }
      Write(item.inside, depth + 1);
    }
  }

  void WriteLine(size_t depth, const Item& item) {
    PageLine line;
    line.depth = depth;
    line.is_text = item.is_text;
    if (NeedsRef(item)) {
      line.ref = refs_.RefFor(tree_, item.place);
    }
    line.text =
        "- " + (item.is_text ? "text: " + item.text
                             : ElementLine(item, line.ref, &line.is_shortened));
    lines_.push_back(std::move(line));
  }

  std::vector<PageLine>& lines() { return lines_; }
  size_t below_depth() const { return below_depth_; }

 private:
  size_t Count(const Items& items) const {
    size_t count = 0;
    for (const Item& item : items) {
      count += (!options_.interactive_only || item.acts) + Count(item.inside);
    }
    return count;
  }

  std::string ElementLine(const Item& item,
                          const std::string& ref,
                          bool* is_shortened) const {
    size_t cut = 0;
    std::string line(item.role.word);
    if (!item.name.empty()) {
      line += " " + Quote(Shorten(item, item.name, kLongName, &cut));
    }
    std::string value;
    if (item.value && !item.value->empty()) {
      value = ": " + Quote(Shorten(item, *item.value, kLongValue, &cut));
    } else {
      value = Text(item, &cut);
    }
    if (!ref.empty()) {
      line += " [ref=" + ref + "]";
    }
    for (const std::string& state : item.states) {
      line += " [" + state + "]";
    }
    if (cut > 0) {
      *is_shortened = true;
      line += " [+" + std::to_string(cut) + " characters]";
    }
    return line + value;
  }

  // What follows the colon of an element without a value.
  std::string Text(const Item& item, size_t* cut) const {
    std::string text = item.text;
    if (options_.interactive_only && item.name.empty() && text.empty()) {
      text = JoinTexts(item);
    }
    if (options_.interactive_only) {
      text = Shorten(item, text, kLongHint, cut);
    }
    return text.empty() ? "" : ": " + text;
  }

  std::string Shorten(const Item& item,
                      const std::string& text,
                      size_t limit,
                      size_t* cut) const {
    const std::string_view start = FirstCharacters(text, limit);
    if (start.size() == text.size() || item.place.node == asked_.node) {
      return text;
    }
    *cut += CountCharacters(std::string_view(text).substr(start.size()));
    return std::string(start) + "...";
  }

  const PageTree& tree_;
  const SnapshotOptions& options_;
  const NodePlace asked_;
  ElementRefs& refs_;
  std::vector<PageLine> lines_;
  size_t below_depth_ = 0;
};

std::string DescribeScroll(const std::optional<ScrollRange>& range,
                           const char* direction) {
  if (!range || range->max <= range->min) {
    return "";
  }
  return std::string(", scrolled ") + direction + " " +
         std::to_string(range->position - range->min) + " of " +
         std::to_string(range->max - range->min);
}

std::string DescribeHeader(const PageTree& tree, const SnapshotHeader& header) {
  std::string text = "Page: " + Quote(header.title) + "\nTab: " + header.tab;
  if (const NodePlace root = tree.Root()) {
    if (root.node->bounds) {
      text += ", viewport " + FormatNumber(root.node->bounds->width) + "x" +
              FormatNumber(root.node->bounds->height);
    }
    text += DescribeScroll(root.node->scroll_y, "down");
    text += DescribeScroll(root.node->scroll_x, "right");
  }
  text += "\n";
  if (header.loading) {
    text += "Still loading.\n";
  }
  if (tree.stale()) {
    text +=
        "Stale: this is an earlier state of the page. Take a new snapshot.\n";
  }
  return text;
}

// Whether |item| is what somebody calls |role|. Who looks for a text does not
// know what the page has made of it.
bool HasRole(const Item& item, const ElementQuery& query) {
  if (query.role.empty()) {
    return true;
  }
  if (item.is_text || query.role != "text") {
    return query.role == (item.is_text ? "text" : item.role.word);
  }
  return !query.text.empty() &&
         (item.role.kind == RoleKind::kHeading || item.role.word == "link" ||
          item.role.word == "button" ||
          item.text.find(query.text) != std::string::npos);
}

// The text of |query| must be squeezed.
bool Fits(const Item& item, const ElementQuery& query) {
  if (!HasRole(item, query)) {
    return false;
  }
  return item.name.find(query.text) != std::string::npos ||
         item.text.find(query.text) != std::string::npos ||
         (item.value &&
          Squeeze(*item.value).find(query.text) != std::string::npos);
}

// The first one from the top, or null.
const Item* FindItem(const Items& items, const ElementQuery& query) {
  for (const Item& item : items) {
    if (Fits(item, query)) {
      return &item;
    }
    if (const Item* const inside = FindItem(item.inside, query)) {
      return inside;
    }
  }
  return nullptr;
}

// With small letters for the capital ones of ASCII.
std::string InSmallLetters(std::string text) {
  for (char& byte : text) {
    if (byte >= 'A' && byte <= 'Z') {
      byte = static_cast<char>(byte - 'A' + 'a');
    }
  }
  return text;
}

// All items for which |fits| is true, but not more than |most|.
template <typename Fits>
void CollectItems(const Items& items,
                  size_t most,
                  const Fits& fits,
                  std::vector<const Item*>& found) {
  for (const Item& item : items) {
    if (found.size() >= most) {
      return;
    }
    if (fits(item)) {
      found.push_back(&item);
    }
    CollectItems(item.inside, most, fits, found);
  }
}

// Like "a heading \"Prices\"".
std::string NameItem(const Item& item) {
  const std::string_view word = item.is_text ? "text" : item.role.word;
  const std::string& name = item.name.empty() ? item.text : item.name;
  const std::string_view start = FirstCharacters(name, kLongHint);
  std::string told =
      std::string_view("aeiou").find(word[0]) == std::string_view::npos ? "a "
                                                                        : "an ";
  told += word;
  if (!name.empty()) {
    told +=
        " " +
        Quote(start.size() == name.size() ? name : std::string(start) + "...");
  }
  return told;
}

// The reference of a frame means the root of the page inside, because that is
// what scrolls. For anything else this is just |place|.
NodePlace FrameAround(const PageTree& tree, const NodePlace& place) {
  return place && place.node->id == place.frame->root ? tree.ParentOf(place)
                                                      : place;
}

}  // namespace

std::string LineOf(const PageLine& line) {
  return std::string(line.depth * 2, ' ') + line.text;
}

PageStart StartOf(const PageText& page, size_t max_characters) {
  constexpr std::string_view kCut = "...\n";
  PageStart start;
  size_t written = 0;
  for (const PageLine& line : page.lines) {
    const std::string text = LineOf(line);
    const size_t size = CountCharacters(text) + 1;  // With its end.
    const size_t room = max_characters - written;
    if (size > room) {
      // Once something is cut, so is all that follows: gaps would mislead.
      if (line.is_text && room > text.find("text: ") + 6 + kCut.size()) {
        start.text += FirstCharacters(text, room - kCut.size());
        start.text += kCut;
      }
      break;
    }
    written += size;
    start.text += text + "\n";
    ++start.lines;
  }
  return start;
}

// They name the parameters of page.read, in quotes, so that a test can find
// them.
std::string NotesOn(size_t lines_cut,
                    size_t below_depth,
                    bool has_shortened,
                    size_t too_deep) {
  const auto lines = [](size_t count) {
    return std::to_string(count) + (count == 1 ? " line" : " lines");
  };
  std::string notes;
  if (lines_cut > 0) {
    notes += lines(lines_cut) +
             " cut here. Read the page with a larger \"characters\", or one "
             "element with its reference as \"ref\".\n";
  }
  if (below_depth > 0) {
    notes += lines(below_depth) +
             " nested deeper left out. Read the page with a larger \"depth\", "
             "or one element with its reference as \"ref\".\n";
  }
  if (has_shortened) {
    notes +=
        "Long names or values are cut. Read the element with its reference "
        "as \"ref\" to see all of it.\n";
  }
  if (too_deep > 0) {
    notes += "The page nests elements too deep to show them all.\n";
  }
  return notes.empty() ? "" : "\n" + notes;
}

PageText ReadLines(const PageTree& tree,
                   const NodePlace& root,
                   const SnapshotHeader& header,
                   const SnapshotOptions& options,
                   ElementRefs& refs) {
  PageText page;
  page.tab = header.tab;
  page.header = DescribeHeader(tree, header) + "\n";
  if (!tree.Root()) {
    page.instead = "There is no page yet.\n";
    return page;
  }
  const NodePlace asked = FrameAround(tree, root);
  Teller teller(tree, asked);
  // The whole page, for the root of the main frame.
  const Items items =
      asked ? teller.TellElement(asked) : teller.TellPage(tree.Root());
  Writer writer(tree, options, asked, refs);
  writer.Write(items);
  page.lines = std::move(writer.lines());
  page.instead = options.interactive_only ? "Nothing to act on here.\n"
                                          : "Nothing here.\n";
  page.below_depth = writer.below_depth();
  page.too_deep = teller.too_deep();
  return page;
}

void TellRefs(const PageTree& tree,
              const PageText& page,
              size_t count,
              ElementRefs& refs) {
  for (size_t i = 0; i < count; ++i) {
    if (!page.lines[i].ref.empty()) {
      refs.Told(tree, page.lines[i].ref);
    }
  }
}

PageStart DescribeStart(const PageText& page, size_t max_characters) {
  PageStart start = StartOf(page, max_characters);
  const auto told = page.lines.begin() + std::ptrdiff_t(start.lines);
  start.text =
      page.header + (page.lines.empty() ? page.instead : start.text) +
      NotesOn(
          page.lines.size() - start.lines, page.below_depth,
          std::any_of(page.lines.begin(), told,
                      [](const PageLine& line) { return line.is_shortened; }),
          page.too_deep);
  return start;
}

PageStart ReadPart(const PageText& page,
                   size_t from,
                   size_t max_characters,
                   bool whole_first) {
  PageStart part;
  size_t written = 0;
  for (size_t i = from; i < page.lines.size(); ++i) {
    const std::string text = LineOf(page.lines[i]) + "\n";
    const size_t size = CountCharacters(text);
    if (size > max_characters - std::min(written, max_characters) &&
        !(whole_first && part.lines == 0)) {
      break;
    }
    part.text += text;
    written += size;
    ++part.lines;
  }
  return part;
}

std::vector<size_t> RemainingHeadings(const PageText& page, size_t from) {
  std::vector<size_t> headings;
  for (size_t i = from; i < page.lines.size() && headings.size() < 20; ++i) {
    if (page.lines[i].text.starts_with("- heading ") &&
        !page.lines[i].ref.empty()) {
      headings.push_back(i);
    }
  }
  return headings;
}

std::string ReadOn(const PageText& page, size_t from) {
  if (from >= page.lines.size()) {
    return "";
  }
  std::string note =
      "\n... " + std::to_string(page.lines.size() - from) +
      " more lines. Read on with page_read({tab: " + Quote(page.tab) +
      ", from: " + std::to_string(from + 1) +
      "}). Or read one element with its \"ref\" or a larger "
      "\"characters\".\n";
  for (const size_t i : RemainingHeadings(page, from)) {
    note +=
        "  from " + std::to_string(i + 1) + ": " + LineOf(page.lines[i]) + "\n";
  }
  return note;
}

std::string DescribePage(const PageTree& tree,
                         const NodePlace& root,
                         const SnapshotHeader& header,
                         const SnapshotOptions& options,
                         ElementRefs& refs) {
  const PageText page = ReadLines(tree, root, header, options, refs);
  PageStart start = DescribeStart(page, options.max_characters);
  TellRefs(tree, page, start.lines, refs);
  return std::move(start.text);
}

std::string DescribeElement(const PageTree& tree,
                            const NodePlace& element,
                            ElementRefs& refs) {
  const PageText page = ReadLines(tree, element, {}, {}, refs);
  TellRefs(tree, page, page.lines.size(), refs);
  std::string text;
  for (const PageLine& line : page.lines) {
    text += LineOf(line) + "\n";
  }
  return text;
}

std::optional<FoundElement> FindElement(const PageTree& tree,
                                        const ElementQuery& query,
                                        ElementRefs& refs) {
  if (!tree.Root()) {
    return std::nullopt;
  }
  Teller teller(tree, {});
  const Items items = teller.TellPage(tree.Root());
  const Item* const found = FindItem(items, {query.role, Squeeze(query.text)});
  if (!found) {
    return std::nullopt;
  }
  const SnapshotOptions options;
  Writer writer(tree, options, {}, refs);
  writer.WriteLine(0, *found);
  const PageLine& line = writer.lines().front();
  if (!line.ref.empty()) {
    refs.Told(tree, line.ref);
  }
  return FoundElement{line.ref, line.text};
}

std::vector<std::string> FindSimilar(const PageTree& tree,
                                     const ElementQuery& query,
                                     size_t most,
                                     ElementRefs& refs) {
  if (!tree.Root()) {
    return {};
  }
  Teller teller(tree, {});
  const Items items = teller.TellPage(tree.Root());
  const std::string text = InSmallLetters(Squeeze(query.text));
  std::vector<const Item*> found;
  if (!text.empty()) {
    CollectItems(
        items, most,
        [&text](const Item& item) {
          for (const std::string& part :
               {item.name, item.text, item.value.value_or("")}) {
            if (InSmallLetters(Squeeze(part)).find(text) != std::string::npos) {
              return true;
            }
          }
          return false;
        },
        found);
  }
  if (found.empty() && !query.role.empty()) {
    CollectItems(
        items, most,
        [&query](const Item& item) {
          return query.role == (item.is_text ? "text" : item.role.word);
        },
        found);
  }
  std::vector<std::string> told;
  for (const Item* const item : found) {
    told.push_back(NameItem(*item));
    if (NeedsRef(*item)) {
      const std::string ref = refs.RefFor(tree, item->place);
      refs.Told(tree, ref);
      told.back() += " [ref=" + ref + "]";
    }
  }
  return told;
}

}  // namespace t1000
