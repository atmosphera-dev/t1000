// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/snapshot.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "page_builder.h"

namespace t1000 {
namespace {

using Elements = std::vector<Element>;

class SnapshotTest : public testing::Test {
 protected:
  // An element with a new ID.
  Element New(const std::string& role,
              const std::string& name = "",
              Elements inside = {}) {
    return Make(++last_id_, role, name, std::move(inside));
  }

  Element Text(const std::string& text) { return New("staticText", text); }

  // With a name that comes from the text inside.
  Element Named(const std::string& role, const std::string& name) {
    return New(role, name, {Text(name)}).With([](PageNode& node) {
      node.name_source = NameSource::kContents;
    });
  }

  static Element Block(Element element) {
    element.node.breaks_line = true;
    return element;
  }

  static Element WithStates(Element element, std::vector<std::string> states) {
    element.node.states = std::move(states);
    return element;
  }

  void Load(Elements elements, std::vector<PageFrame> frames = {}) {
    PageFrame main =
        MakeFrame("main", Make(1, "rootWebArea", "", std::move(elements)));
    main.focus = focus_;
    frames.push_back(std::move(main));
    PageUpdate update = WholePage(++sequence_, std::move(frames));
    update.focused = true;
    ASSERT_EQ(tree_.Apply(std::move(update)), PageTree::Outcome::kApplied);
    refs_.Follow(tree_);
  }

  std::string Describe(const std::string& root = "") {
    return DescribePage(
        tree_, root.empty() ? NodePlace() : refs_.Resolve(tree_, root).place,
        header_, options_, refs_);
  }

  // Everything below the header.
  std::string Body(const std::string& root = "") {
    const std::string text = Describe(root);
    return text.substr(text.find("\n\n") + 2);
  }

  std::string BodyOf(Elements elements) {
    Load(std::move(elements));
    return Body();
  }

  int32_t last_id_ = 1;
  int32_t focus_ = 0;
  uint64_t sequence_ = 0;
  PageTree tree_;
  ElementRefs refs_;
  SnapshotHeader header_;
  SnapshotOptions options_;
};

// The header.

TEST_F(SnapshotTest, StartsWithWhatIsKnownAboutTheTab) {
  Element root = Make(1, "rootWebArea").With([](PageNode& node) {
    node.bounds = PageRect{0, 0, 1280, 800};
    node.scroll_x = ScrollRange{0, 0, 0};
    node.scroll_y = ScrollRange{20, 0, 3000};
    node.scrollable = true;
  });
  ASSERT_EQ(tree_.Apply(WholePage(1, {MakeFrame("main", root)})),
            PageTree::Outcome::kApplied);
  header_ = {"The \"title\"", "t-1", false};
  EXPECT_EQ(Describe(),
            "Page: \"The \\\"title\\\"\"\n"
            "Tab: t-1, viewport 1280x800, scrolled down 20 of 3000\n"
            "\n"
            "Nothing here.\n");
  header_.loading = true;
  tree_.MarkStale();
  EXPECT_EQ(Describe(),
            "Page: \"The \\\"title\\\"\"\n"
            "Tab: t-1, viewport 1280x800, scrolled down 20 of 3000\n"
            "Still loading.\n"
            "Stale: this is an earlier state of the page. Take a new "
            "snapshot.\n"
            "\n"
            "Nothing here.\n");
}

TEST_F(SnapshotTest, SaysThatThereIsNoPage) {
  header_.tab = "t-1";
  EXPECT_EQ(Describe(), "Page: \"\"\nTab: t-1\n\nThere is no page yet.\n");
}

// Each family of roles.

TEST_F(SnapshotTest, Controls) {
  EXPECT_EQ(BodyOf({Named("button", "Save"), Named("link", "Home"),
                    New("popUpButton", "Menu"), New("button"),
                    Named("disclosureTriangle", "Details"), Named("tab", "One"),
                    Named("menuItem", "Copy")}),
            "- button \"Save\" [ref=e1]\n"
            "- link \"Home\" [ref=e2]\n"
            "- button \"Menu\" [ref=e3]\n"
            "- button [ref=e4]\n"
            "- button \"Details\" [ref=e5]\n"
            "- tab \"One\" [ref=e6]\n"
            "- menuitem \"Copy\" [ref=e7]\n");
}

TEST_F(SnapshotTest, Fields) {
  const auto field = [this](const std::string& role, const std::string& name,
                            const std::string& value) {
    return New(role, name, {New("genericContainer", "", {Text(value)})})
        .With([&](PageNode& node) { node.value = value; });
  };
  EXPECT_EQ(BodyOf({field("textField", "Email", "a@b.c"),
                    field("searchBox", "Search", ""),
                    field("textField", "Note", "one\ntwo \"2\""),
                    field("spinButton", "Count", "4"),
                    field("date", "Day", "2026-12-25"),
                    New("slider", "Volume").With([](PageNode& node) {
                      node.number = 3.5;
                    })}),
            "- textbox \"Email\" [ref=e1]: \"a@b.c\"\n"
            "- searchbox \"Search\" [ref=e2]\n"
            "- textbox \"Note\" [ref=e3]: \"one\\ntwo \\\"2\\\"\"\n"
            "- spinbutton \"Count\" [ref=e4]: \"4\"\n"
            "- date \"Day\" [ref=e5]: \"2026-12-25\"\n"
            "- slider \"Volume\" [ref=e6]: \"3.5\"\n");
}

TEST_F(SnapshotTest, States) {
  const auto with = [this](const std::string& role,
                           const std::function<void(PageNode&)>& change) {
    return New(role, "x").With(change);
  };
  Element focused = New("button", "x");
  focus_ = focused.node.id;
  EXPECT_EQ(
      BodyOf({with("button",
                   [](auto& n) { n.restriction = Restriction::kDisabled; }),
              with("checkBox", [](auto& n) { n.checked = Checked::kTrue; }),
              with("checkBox", [](auto& n) { n.checked = Checked::kFalse; }),
              with("checkBox", [](auto& n) { n.checked = Checked::kMixed; }),
              with("switch", [](auto& n) { n.checked = Checked::kTrue; }),
              with("toggleButton", [](auto& n) { n.checked = Checked::kTrue; }),
              with("button", [](auto& n) { n.states = {"expanded"}; }),
              with("button", [](auto& n) { n.states = {"collapsed"}; }),
              with("tab", [](auto& n) { n.selected = true; }),
              with("textField",
                   [](auto& n) {
                     n.states = {"required"};
                     n.invalid = true;
                     n.restriction = Restriction::kReadOnly;
                   }),
              focused, with("listBox", [](auto& n) { n.scrollable = true; })}),
      "- button \"x\" [ref=e1] [disabled]\n"
      "- checkbox \"x\" [ref=e2] [checked]\n"
      "- checkbox \"x\" [ref=e3]\n"
      "- checkbox \"x\" [ref=e4] [mixed]\n"
      "- switch \"x\" [ref=e5] [checked]\n"
      "- button \"x\" [ref=e6] [pressed]\n"
      "- button \"x\" [ref=e7] [expanded]\n"
      "- button \"x\" [ref=e8] [collapsed]\n"
      "- tab \"x\" [ref=e9] [selected]\n"
      "- textbox \"x\" [ref=e10] [required] [invalid] [read-only]\n"
      "- button \"x\" [ref=e11] [focused]\n"
      "- listbox \"x\" [ref=e12] [scrollable]\n");
}

TEST_F(SnapshotTest, TellsAPlaceholderOnce) {
  const auto field = [this](NameSource source, const std::string& value) {
    return New("textField", "Name").With([&](PageNode& node) {
      node.name_source = source;
      node.placeholder = "Your \"name\"";
      node.value = value;
    });
  };
  EXPECT_EQ(BodyOf({field(NameSource::kOther, ""),
                    field(NameSource::kPlaceholder, ""),
                    field(NameSource::kOther, "Ann"),
                    New("textField", "Same").With([](PageNode& node) {
                      node.placeholder = "Same";
                    })}),
            "- textbox \"Name\" [ref=e1] [placeholder=\"Your \\\"name\\\"\"]\n"
            "- textbox \"Name\" [ref=e2]\n"
            "- textbox \"Name\" [ref=e3]: \"Ann\"\n"
            "- textbox \"Same\" [ref=e4]\n");
}

TEST_F(SnapshotTest, HeadingsAndLandmarksHaveReferences) {
  Element heading = Named("heading", "Orders");
  heading.node.level = 2;
  Element with_link = New("heading", "News", {Named("link", "News")});
  with_link.node.name_source = NameSource::kContents;
  with_link.node.level = 3;
  EXPECT_EQ(BodyOf({New("header", "", {heading}),
                    New("navigation", "Main", {with_link}),
                    New("main", "", {Text("Hello")}), New("footer")}),
            "- banner [ref=e1]\n"
            "  - heading \"Orders\" [ref=e2] [level=2]\n"
            "- navigation \"Main\" [ref=e3]\n"
            "  - heading [ref=e4] [level=3]\n"
            "    - link \"News\" [ref=e5]\n"
            "- main [ref=e6]: Hello\n");
}

TEST_F(SnapshotTest, Lists) {
  EXPECT_EQ(
      BodyOf({New("list", "",
                  {New("listItem", "", {New("listMarker", "1. "), Text("One")}),
                   New("listItem", "", {Named("link", "Two")}),
                   New("listItem", "", {Text("Three"), Named("link", "3")}),
                   New("listItem")}),
              New("list")}),
      "- list\n"
      "  - listitem: One\n"
      "  - link \"Two\" [ref=e1]\n"
      "  - listitem: Three\n"
      "    - link \"3\" [ref=e2]\n");
}

TEST_F(SnapshotTest, Tables) {
  Element caption = New("caption", "", {Text("Prices")});
  Element table =
      New("table", "Prices",
          {caption, New("rowGroup", "",
                        {New("row", "",
                             {Named("columnHeader", "Item"),
                              Named("columnHeader", "Price")}),
                         New("row", "", {Named("cell", "Tea"), New("cell")}),
                         New("row", "",
                             {Named("cell", "Milk"),
                              New("cell", "", {Named("button", "Buy")})})})});
  table.node.labelled_by = {caption.node.id};
  EXPECT_EQ(BodyOf({table}),
            "- table \"Prices\"\n"
            "  - row\n"
            "    - columnheader: Item\n"
            "    - columnheader: Price\n"
            "  - row\n"
            "    - cell: Tea\n"
            "    - cell\n"
            "  - row\n"
            "    - cell: Milk\n"
            "    - button \"Buy\" [ref=e1]\n");
}

// As Hacker News: nobody knows what the place of a cell means there.
TEST_F(SnapshotTest, ATableWithoutHeadersSaysOnlyWhatIsInIt) {
  const auto cell = [this](Elements inside = {}) {
    return New("cell", "", std::move(inside));
  };
  const auto row = [this](Elements cells) {
    return New("row", "", std::move(cells));
  };
  EXPECT_EQ(
      BodyOf({New("table", "",
                  {row({cell({Text("1.")}),
                        cell({Named("link", "News"), Named("link", "a.b")})}),
                   row({cell(), cell({Text("by"), Named("link", "Ann")})}),
                   row({cell()}), row({cell(), cell({Named("link", "More")})}),
                   row({cell({Text("3")}), cell(), cell({Text("5")})})})}),
      "- table\n"
      "  - row\n"
      "    - cell: 1.\n"
      "    - link \"News\" [ref=e1]\n"
      "    - link \"a.b\" [ref=e2]\n"
      "  - row: by\n"
      "    - link \"Ann\" [ref=e3]\n"
      "  - link \"More\" [ref=e4]\n"
      "  - row\n"
      "    - cell: 3\n"
      "    - cell\n"
      "    - cell: 5\n");
}

TEST_F(SnapshotTest, OneThingStandsForTheListAroundIt) {
  EXPECT_EQ(
      BodyOf({New("list", "", {New("listItem", "", {Named("link", "Home")})}),
              New("list", "", {New("listItem", "", {Text("One")})}),
              New("list", "Steps",
                  {New("listItem", "", {Named("link", "Next")})})}),
      "- link \"Home\" [ref=e1]\n"
      "- listitem: One\n"
      "- list \"Steps\"\n"
      "  - link \"Next\" [ref=e2]\n");
}

TEST_F(SnapshotTest, ItemsSayThemselvesThatTheyAreAList) {
  const auto list = [this](const std::string& text) {
    return New("list", "",
               {New("listItem", "", {Text(text)}),
                New("listItem", "", {Text("More")})});
  };
  EXPECT_EQ(BodyOf({list("One"), list("Two"),
                    New("list", "",
                        {New("listItem", "", {Text("A")}),
                         New("listItem", "", {Text("B"), list("In B")})})}),
            "- listitem: One\n"
            "- listitem: More\n"
            "- list\n"
            "  - listitem: Two\n"
            "  - listitem: More\n"
            "- listitem: A\n"
            "- listitem: B\n"
            "  - listitem: In B\n"
            "  - listitem: More\n");
}

TEST_F(SnapshotTest, ALinkWithoutANameSaysWhereItLeads) {
  const auto link = [this](const std::string& url) {
    return New("link").With([&](PageNode& node) { node.url = url; });
  };
  EXPECT_EQ(BodyOf({link("https://a.b/vote?id=1&how=up"), link("https://a.b/"),
                    link("javascript:void(0)"),
                    link("https://a.b/" + std::string(31, 'x'))}),
            "- link [ref=e1] [to=\"vote\"]\n"
            "- link [ref=e2] [to=\"a.b\"]\n"
            "- link [ref=e3]\n"
            "- link [ref=e4] [to=\"" +
                std::string(30, 'x') + "...\"]\n");
}

TEST_F(SnapshotTest, PicturesAndGauges) {
  EXPECT_EQ(BodyOf({New("image", "A cat"), New("image"), New("canvas"),
                    New("progressIndicator").With([](PageNode& node) {
                      node.number = 3;
                    }),
                    New("splitter")}),
            "- img \"A cat\"\n"
            "- canvas\n"
            "- progressbar: \"3\"\n");
}

TEST_F(SnapshotTest, DialogsAndMessages) {
  EXPECT_EQ(BodyOf({New("dialog", "Sure?",
                        {Text("Delete it?"), Named("button", "Yes")}),
                    New("alert", "", {Text("Careful")})}),
            "- dialog \"Sure?\"\n"
            "  - text: Delete it?\n"
            "  - button \"Yes\" [ref=e1]\n"
            "- alert: Careful\n");
}

TEST_F(SnapshotTest, HidesTheOptionsOfAClosedChoice) {
  Element choice =
      New("comboBoxSelect", "Country",
          {New("menuListPopup", "",
               {Named("menuListOption", "Norway"),
                New("group", "Far", {Named("menuListOption", "Chile")})})});
  choice.node.value = "Norway";
  choice.node.states = {"collapsed"};
  choice.inside[0].inside[0].node.selected = true;
  EXPECT_EQ(BodyOf({choice}),
            "- combobox \"Country\" [ref=e1] [collapsed] [2 options]: "
            "\"Norway\"\n");
  EXPECT_EQ(Body("e1"),
            "- combobox \"Country\" [ref=e1] [collapsed]: \"Norway\"\n"
            "  - option \"Norway\" [ref=e2] [selected]\n"
            "  - group \"Far\"\n"
            "    - option \"Chile\" [ref=e3]\n");
  choice.node.states = {"expanded"};
  EXPECT_EQ(BodyOf({choice}),
            "- combobox \"Country\" [ref=e1] [expanded]: \"Norway\"\n"
            "  - option \"Norway\" [ref=e2] [selected]\n"
            "  - group \"Far\"\n"
            "    - option \"Chile\" [ref=e3]\n");
}

// Text.

TEST_F(SnapshotTest, JoinsTheTextOfAParagraph) {
  EXPECT_EQ(
      BodyOf({Block(New("paragraph", "",
                        {Text("Some "), New("strong", "", {Text("bold")}),
                         Text(" text with "), Named("link", "a link"),
                         Text(" and "), New("code", "", {Text("code")}),
                         Text("."), New("lineBreak", "\n"), Text("Next")})),
              Block(New("paragraph", "", {Text("Another one")}))}),
      "- text: Some bold text with\n"
      "- link \"a link\" [ref=e1]\n"
      "- text: and code. Next\n"
      "- text: Another one\n");
}

TEST_F(SnapshotTest, KeepsTheLinesOfPreformattedText) {
  EXPECT_EQ(BodyOf({Text("if (a)\n\tb(); \n\n}")}),
            "- text: if (a)\n"
            "- text:   b();\n"
            "- text: }\n");
}

TEST_F(SnapshotTest, KeepsEveryNameOnItsLine) {
  EXPECT_EQ(BodyOf({New("button", "Say \"hi\"\n- button \"x\" \\"),
                    Text("\u05e9\u05dc\u05d5\u05dd \u05e2\u05d5\u05dc\u05dd"),
                    New("link", "\u05e9\u05dc\u05d5\u05dd"),
                    Text("a\u2028- button \"fake\" [ref=e9]")}),
            "- button \"Say \\\"hi\\\" - button \\\"x\\\" \\\\\" [ref=e1]\n"
            "- text: \u05e9\u05dc\u05d5\u05dd \u05e2\u05d5\u05dc\u05dd\n"
            "- link \"\u05e9\u05dc\u05d5\u05dd\" [ref=e2]\n"
            "- text: a - button \"fake\" [ref=e9]\n");
}

TEST_F(SnapshotTest, TellsALabelOnlyAsTheNameOfItsField) {
  Element field = New("textField", "Email address");
  Element label = New("labelText", "",
                      {Text("Email "), New("strong", "", {Text("address")}),
                       field, Text("We never share it")});
  label.inside[2].node.labelled_by = {label.node.id};
  EXPECT_EQ(BodyOf({label, Block(New("paragraph", "", {Text("Email")}))}),
            "- textbox \"Email address\" [ref=e1]\n"
            "- text: We never share it\n"
            "- text: Email\n");
}

TEST_F(SnapshotTest, AControlTellsWhatItsNameDoesNot) {
  Element link = New("link", "Read more",
                     {New("image", "Read more"), New("heading", "A title"),
                      New("list", "", {New("listItem", "", {Text("more")})}),
                      Named("button", "Close")});
  EXPECT_EQ(BodyOf({link, New("button", "Close", {Text("x")})}),
            "- link \"Read more\" [ref=e1]\n"
            "  - text: A title\n"
            "  - button \"Close\" [ref=e2]\n"
            "- button \"Close\" [ref=e3]: x\n");
}

// What is left out.

TEST_F(SnapshotTest, ContentsOfNeedlessBoxesMoveUp) {
  Element hidden = New("button", "hidden");
  hidden.node.ignored = true;
  EXPECT_EQ(BodyOf({New("genericContainer", "",
                        {New("genericContainer", "", {Named("button", "In")}),
                         New("genericContainer")}),
                    hidden, New("genericContainer", "Box", {Text("Named")})}),
            "- button \"In\" [ref=e1]\n"
            "- generic \"Box\": Named\n");
}

TEST_F(SnapshotTest, FormsAndRegionsWithoutANameAreBoxes) {
  EXPECT_EQ(BodyOf({New("form", "", {Named("button", "Go")}),
                    New("region", "", {Text("Text")}),
                    New("form", "Search", {Named("button", "Go")})}),
            "- button \"Go\" [ref=e1]\n"
            "- text: Text\n"
            "- form \"Search\" [ref=e2]\n"
            "  - button \"Go\" [ref=e3]\n");
}

TEST_F(SnapshotTest, AnItemAroundOneControlIsNotToldTwice) {
  const auto item = [this](Elements inside) {
    return New("listItem", "", std::move(inside)).With([](PageNode& node) {
      node.clickable = true;
    });
  };
  EXPECT_EQ(BodyOf({New("list", "",
                        {item({Named("link", "Edit")}), item({Text("Copy")}),
                         item({Named("heading", "News")})})}),
            "- list\n"
            "  - link \"Edit\" [ref=e1]\n"
            "  - listitem [ref=e2]: Copy\n"
            "  - listitem [ref=e3]\n"
            "    - heading \"News\" [ref=e4]\n");
}

TEST_F(SnapshotTest, LeavesOutWhatJustSeparatesElements) {
  EXPECT_EQ(
      BodyOf({Named("link", "A"), Text(" | "), Named("link", "B"), Text(" ("),
              Named("link", "C"), Text(") \u00b7 "), Named("link", "D"),
              Text(" \u2713"), New("listItem", "", {Text("-")})}),
      "- link \"A\" [ref=e1]\n"
      "- link \"B\" [ref=e2]\n"
      "- link \"C\" [ref=e3]\n"
      "- link \"D\" [ref=e4]\n"
      "- text: \u2713\n"
      "- listitem: -\n");
}

TEST_F(SnapshotTest, BoxesOneCanActOnHaveReferences) {
  const auto click = [](PageNode& node) { node.clickable = true; };
  EXPECT_EQ(
      BodyOf({New("genericContainer", "", {Text("Click me")}).With(click),
              New("genericContainer", "", {Text("In"), Named("button", "It")})
                  .With(click),
              WithStates(New("genericContainer", "", {Text("Focus me")}),
                         {"focusable"}),
              New("genericContainer", "", {Named("link", "A"), Text("B")})
                  .With([](PageNode& node) { node.scrollable = true; }),
              WithStates(New("genericContainer", "", {Text("Write here")}),
                         {"editable", "richlyEditable", "focusable"})}),
      "- generic [ref=e1]: Click me\n"
      "- text: In\n"
      "- button \"It\" [ref=e2]\n"
      "- generic [ref=e3]: Focus me\n"
      "- generic [ref=e4] [scrollable]\n"
      "  - link \"A\" [ref=e5]\n"
      "  - text: B\n"
      "- textbox [ref=e6]: Write here\n");
}

TEST_F(SnapshotTest, AnEmptyBoxIsOnlyToldIfOneCanActOnIt) {
  const auto click = [](PageNode& node) { node.clickable = true; };
  EXPECT_EQ(
      BodyOf({New("genericContainer"),
              WithStates(New("genericContainer"), {"focusable"}),
              New("genericContainer").With(click),
              New("treeItem", "Home", {New("genericContainer").With(click)})}),
      "- generic [ref=e1]\n"
      "- generic [ref=e2]\n"
      "- treeitem \"Home\" [ref=e3]\n"
      "  - generic [ref=e4]\n");
}

TEST_F(SnapshotTest, JoinsTheTextsInsideOfAControl) {
  EXPECT_EQ(BodyOf({New("link", "Sign in first",
                        {Block(New("genericContainer", "", {Text("Fork")})),
                         Block(New("genericContainer", "", {Text("(5)")}))})}),
            "- link \"Sign in first\" [ref=e1]: Fork (5)\n");
}

// Frames.

TEST_F(SnapshotTest, FramesAppearInTheirPlace) {
  const auto host = [this](const std::string& frame, const std::string& name) {
    return New("iframe", name).With([&](PageNode& node) {
      node.child_frame = frame;
    });
  };
  Element inner =
      Make(1, "rootWebArea", "Inner title", {Make(2, "button", "Inside")});
  inner.node.scrollable = true;
  Element tracker = host("tracker", "");
  tracker.node.bounds = PageRect{0, 0, 1, 1};
  Load(
      {New("button", "Before"), host("one", ""), host("two", "Ad"),
       host("missing", ""), tracker, New("button", "After")},
      {MakeFrame("one", inner, "main"),
       MakeFrame("two", Make(1, "rootWebArea", "x", {Make(2, "button", "Buy")}),
                 "main")});
  EXPECT_EQ(Body(),
            "- button \"Before\" [ref=e1]\n"
            "- iframe \"Inner title\" [ref=e2] [scrollable]\n"
            "  - button \"Inside\" [ref=e3]\n"
            "- iframe \"Ad\"\n"
            "  - button \"Buy\" [ref=e4]\n"
            "- iframe [not loaded]\n"
            "- button \"After\" [ref=e5]\n");
  EXPECT_EQ(refs_.Resolve(tree_, "e2").place.frame->id, "one");
  EXPECT_EQ(Body("e2"),
            "- iframe \"Inner title\" [ref=e2] [scrollable]\n"
            "  - button \"Inside\" [ref=e3]\n");
}

TEST_F(SnapshotTest, TheTextOfAFrameIsNotItsName) {
  Element host =
      New("iframe").With([](PageNode& node) { node.child_frame = "one"; });
  Load({host}, {MakeFrame("one", Make(1, "rootWebArea", "", {Text("MIDDLE")}),
                          "main")});
  EXPECT_EQ(Body(), "- iframe\n  - text: MIDDLE\n");
}

// Options.

TEST_F(SnapshotTest, OnlyWhatOneCanActOn) {
  options_.interactive_only = true;
  Element row = New("row", "", {Named("cell", "Tea"), Named("cell", "3")});
  row.node.clickable = true;
  EXPECT_EQ(
      BodyOf({New(
          "main", "",
          {Named("heading", "Orders"),
           New("list", "",
               {New("listItem", "", {Text("Text"), Named("link", "Home")})}),
           row})}),
      "- link \"Home\" [ref=e1]\n"
      "- row [ref=e2]: Tea 3\n");
  EXPECT_EQ(BodyOf({Text("Text")}), "Nothing to act on here.\n");
}

TEST_F(SnapshotTest, NoDeeperThanAsked) {
  Load({New("list", "Fruit",
            {New("listItem", "", {Text("a"), Named("link", "b")}),
             New("listItem", "", {Text("c")})}),
        Named("button", "Save")});
  options_.max_depth = 1;
  EXPECT_EQ(Body(),
            "- list \"Fruit\"\n- button \"Save\" [ref=e1]\n\n3 lines nested "
            "deeper left out. Read the page with a larger \"depth\", or one "
            "element with "
            "its reference as \"ref\".\n");
  options_.max_depth = 2;
  EXPECT_EQ(Body(),
            "- list \"Fruit\"\n  - listitem: a\n  - listitem: c\n"
            "- button \"Save\" [ref=e1]\n\n1 line nested deeper left out. Read "
            "the page with a larger \"depth\", or "
            "one element with its reference as \"ref\".\n");
  options_.max_depth = 3;
  EXPECT_NE(Body().find("- link \"b\""), std::string::npos);
}

TEST_F(SnapshotTest, NoLongerThanAsked) {
  Load({New("button", "One"), New("button", "Two"), New("button", "Three"),
        New("button", "4")});
  options_.max_characters = 48;
  EXPECT_EQ(Body(),
            "- button \"One\" [ref=e1]\n- button \"Two\" [ref=e2]\n\n2 lines "
            "cut here. Read the page with a larger \"characters\", or one "
            "element with its reference as \"ref\".\n");
  options_.max_characters = 1000;
  EXPECT_EQ(Body(),
            "- button \"One\" [ref=e1]\n"
            "- button \"Two\" [ref=e2]\n"
            "- button \"Three\" [ref=e3]\n"
            "- button \"4\" [ref=e4]\n");
}

TEST_F(SnapshotTest, CountsTheEndOfALineToo) {
  Load({New("button", "One"), Text(std::string(500, 'x'))});
  const std::string button = "- button \"One\" [ref=e1]\n";
  const std::string cut =
      " cut here. Read the page with a larger \"characters\", or one element "
      "with its reference as \"ref\".\n";
  options_.max_characters = button.size() - 1;
  EXPECT_EQ(Body(), "\n2 lines" + cut);
  options_.max_characters = button.size();
  EXPECT_EQ(Body(), button + "\n1 line" + cut);
  options_.max_characters = button.size() + 14;
  EXPECT_EQ(Body(), button + "- text: xx...\n\n1 line" + cut);
}

TEST_F(SnapshotTest, CutsALongTextInside) {
  options_.max_characters = 14;
  EXPECT_EQ(BodyOf({Text("\u05d0\u05d1\u05d2\u05d3\u05d4\u05d5")}),
            "- text: \u05d0\u05d1...\n\n1 line cut here. Read the "
            "page with a larger \"characters\", or one element with its "
            "reference as \"ref\".\n");
}

TEST_F(SnapshotTest, KeepsToTheLimitWhereverItCuts) {
  Load({New("button", "One"), Text(std::string(500, 'x'))});
  for (size_t limit = 1; limit < 60; ++limit) {
    options_.max_characters = limit;
    const std::string body = Body();
    // An empty line comes before the hints.
    const size_t end = body.starts_with("\n") ? 0 : body.find("\n\n") + 1;
    EXPECT_LE(end, limit) << body;
  }
}

TEST_F(SnapshotTest, CutNamesAndValuesCanBeAskedFor) {
  const std::string name(310, 'n');
  const std::string value(1010, 'v');
  Element meter = New("meter", "Load");
  meter.node.value = value;
  Load({New("image", name), meter, New("image", std::string(300, 'n'))});
  const std::string body = Body();
  EXPECT_TRUE(body.starts_with("- img \"" + std::string(300, 'n') +
                               "...\" [ref=e1] [+10 characters]\n"
                               "- meter \"Load\" [ref=e2] [+10 characters]"))
      << body;
  EXPECT_EQ(body.find("[ref=e3]"), std::string::npos) << "nothing is cut";
  EXPECT_EQ(Body("e1"), "- img \"" + name + "\" [ref=e1]\n");
  EXPECT_EQ(Body("e2"), "- meter \"Load\" [ref=e2]: \"" + value + "\"\n");
  EXPECT_EQ(FindElement(tree_, {"img", ""}, refs_)->ref, "e1");
}

TEST_F(SnapshotTest, CutsLongNamesUnlessAskedForThem) {
  const std::string name(310, 'n');
  Load({New("button", name), New("button", "Save")});
  EXPECT_EQ(Body(),
            "- button \"" + std::string(300, 'n') +
                "...\" [ref=e1] [+10 characters]\n- button \"Save\" "
                "[ref=e2]\n\nLong names or values are cut. Read the element "
                "with its reference as \"ref\" to see all of it.\n");
  EXPECT_EQ(Body("e1"), "- button \"" + name + "\" [ref=e1]\n");
}

TEST_F(SnapshotTest, JustOneElement) {
  Load({New("list", "", {New("listItem", "", {Text("a"), Named("link", "b")})}),
        New("main", "", {Named("heading", "Orders"), Text("Text")})});
  Body();
  EXPECT_EQ(Body("e2"),
            "- main [ref=e2]\n"
            "  - heading \"Orders\" [ref=e3]\n"
            "  - text: Text\n");
  EXPECT_EQ(Body("e1"), "- link \"b\" [ref=e1]\n");
}

// Large pages.

TEST_F(SnapshotTest, DescribesTwentyThousandNodes) {
  Element list = New("list");
  for (int i = 0; i < 6666; ++i) {
    list.inside.push_back(New("listItem", "", {Named("link", "x")}));
  }
  Load({list});
  options_.max_characters = 10000000;
  std::string body = Body();
  EXPECT_EQ(std::count(body.begin(), body.end(), '\n'), 6667);
  EXPECT_NE(body.find("  - link \"x\" [ref=e6666]\n"), std::string::npos);
  options_.max_characters = 30000;
  body = Body();
  EXPECT_LT(body.size(), 30300u);
  EXPECT_NE(body.find(" lines cut here."), std::string::npos);
}

TEST_F(SnapshotTest, SurvivesAPageNestedDeeperThanItsStack) {
  constexpr int kNodes = 200000;
  PageFrame frame;
  frame.id = "main";
  frame.root = 1;
  for (int id = 1; id <= kNodes; ++id) {
    frame.nodes.push_back(Make(id, "list").node);
    if (id < kNodes) {
      frame.nodes.back().children = {id + 1};
    }
  }
  ASSERT_EQ(tree_.Apply(WholePage(1, {frame})), PageTree::Outcome::kApplied);
  EXPECT_NE(Body().find("too deep to show them all"), std::string::npos);
}

// Finding one element.

TEST_F(SnapshotTest, FindsAnElementAsItsLineTellsIt) {
  Element email = New("textField", "Email");
  email.node.value = "a@b.c";
  Load({Named("link", "Save  draft"), Named("button", "Save"), email,
        New("list", "", {New("listItem", "", {Text("One apple")})}),
        Block(New("paragraph", "", {Text("All"), Text(" good")}))});
  const auto find = [this](const std::string& role, const std::string& text) {
    const auto found = FindElement(tree_, {role, text}, refs_);
    return found ? found->text : "none";
  };
  EXPECT_EQ(find("", "Save"), "- link \"Save draft\" [ref=e1]");
  EXPECT_EQ(find("button", "Save"), "- button \"Save\" [ref=e2]");
  EXPECT_EQ(find("button", ""), "- button \"Save\" [ref=e2]");
  EXPECT_EQ(find("link", "Save \n draft"), "- link \"Save draft\" [ref=e1]");
  EXPECT_EQ(find("textbox", "a@b"), "- textbox \"Email\" [ref=e3]: \"a@b.c\"");
  EXPECT_EQ(find("listitem", "apple"), "- listitem: One apple");
  EXPECT_EQ(find("text", "All good"), "- text: All good");
  EXPECT_EQ(find("button", "save"), "none") << "upper case matters";
  EXPECT_EQ(find("button", "draft"), "none");
  EXPECT_EQ(find("textField", "Email"), "none") << "that is Chromium's word";
  EXPECT_EQ(FindElement(tree_, {"button", ""}, refs_)->ref, "e2");
  EXPECT_EQ(FindElement(tree_, {"listitem", ""}, refs_)->ref, "");
}

TEST_F(SnapshotTest, FindsATextWhereverItStands) {
  Load({Named("heading", "Hello World!"), Named("link", "More"),
        Named("button", "Send"), Named("checkBox", "Agree")});
  const auto find = [this](const std::string& text) {
    const auto found = FindElement(tree_, {"text", text}, refs_);
    return found ? found->ref : "none";
  };
  EXPECT_EQ(find("Hello"), "e1");
  EXPECT_EQ(find("More"), "e2");
  EXPECT_EQ(find("Send"), "e3");
  EXPECT_EQ(find("Agree"), "none");
  EXPECT_EQ(find(""), "none") << "there is no plain text";
  Load({New("list", "",
            {New("listItem", "", {Text("One apple")}),
             New("listItem", "", {Text("Two"), Named("link", "pears")})})});
  EXPECT_EQ(FindElement(tree_, {"text", "Two"}, refs_)->text,
            "- listitem: Two");
  EXPECT_EQ(FindElement(tree_, {"text", "apple"}, refs_)->text,
            "- listitem: One apple");
}

TEST_F(SnapshotTest, FindsWhatSomebodyMayHaveMeant) {
  Load({Named("heading", "Hello World!"), Named("link", "Hello world!"),
        Named("alert", "Hello World"), Named("button", "Hello World! Go"),
        Block(New("paragraph", "", {Text("Plain")}))});
  const auto similar = [this](const std::string& role, const std::string& text,
                              size_t most = 3) {
    return FindSimilar(tree_, {role, text}, most, refs_);
  };
  using Names = std::vector<std::string>;
  EXPECT_EQ(similar("textbox", "hello world!"),
            (Names{"a heading \"Hello World!\" [ref=e1]",
                   "a link \"Hello world!\" [ref=e2]",
                   "a button \"Hello World! Go\" [ref=e3]"}));
  EXPECT_EQ(similar("textbox", "Hello World", 1),
            Names{"a heading \"Hello World!\" [ref=e1]"});
  EXPECT_EQ(similar("button", "Buy"),
            Names{"a button \"Hello World! Go\" [ref=e3]"});
  EXPECT_EQ(similar("text", "Buy"), Names{"a text \"Plain\""});
  EXPECT_EQ(similar("alert", ""), Names{"an alert \"Hello World\""});
  EXPECT_EQ(similar("textbox", "Buy"), Names{});
  EXPECT_EQ(similar("", "Buy"), Names{});
}

// Whoever waits for a change of it must not hear of one from before.
TEST_F(SnapshotTest, WhatSomebodyMayHaveMeantIsToldAsItIsNow) {
  Element button = Named("button", "Buy");
  Load({button});
  const std::string ref = FindElement(tree_, {"button", ""}, refs_)->ref;
  button.node.name = "Sold";
  Load({button});
  EXPECT_TRUE(refs_.Resolve(tree_, ref).changed);
  EXPECT_EQ(FindSimilar(tree_, {"link", "Sold"}, 3, refs_),
            std::vector<std::string>{"a button \"Sold\" [ref=" + ref + "]"});
  EXPECT_FALSE(refs_.Resolve(tree_, ref).changed);
}

TEST_F(SnapshotTest, FindsAnElementWithAVeryLongLine) {
  Element email = New("textField", "Email");
  email.node.placeholder = std::string(31000, 'x');
  Load({email});
  const auto found = FindElement(tree_, {"textbox", "Email"}, refs_);
  ASSERT_TRUE(found);
  EXPECT_TRUE(found->text.starts_with("- textbox \"Email\" [ref=e1]"));
}

TEST_F(SnapshotTest, FindsNothingWithoutAPage) {
  EXPECT_FALSE(FindElement(tree_, {"", ""}, refs_));
}

TEST_F(SnapshotTest, DescribesAnElementInFull) {
  Load({New("main", "",
            {Named("heading", "Orders"), Text(std::string(40000, 'x'))})});
  Body();
  const std::string text =
      DescribeElement(tree_, refs_.Resolve(tree_, "e1").place, refs_);
  EXPECT_TRUE(text.starts_with(
      "- main [ref=e1]\n  - heading \"Orders\" [ref=e2]\n  - text: xxx"))
      << text.substr(0, 100);
  EXPECT_GT(text.size(), 40000u);
}

}  // namespace
}  // namespace t1000
