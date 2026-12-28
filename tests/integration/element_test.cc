// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Elements of real pages, as those see them who build the pages.
#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

#include "session_fixture.h"

namespace t1000 {
namespace {

const std::string kAgent = InputCaller({"one", CallerKind::kAgent});

class ElementTest : public SessionTest {
 protected:
  void Show(const std::string& html) {
    session_ = OpenSession();
    ASSERT_NE(session_, "");
    tab_ = OpenTab(session_);
    server_.SetPage("/shop", "<!doctype html><title>shop</title>" + html);
    ExpectLoads(tab_, "/shop", "shop");
  }
  // The references of all elements whose line has |start|.
  std::vector<std::string> RefsOf(const std::string& start) {
    Pending<ReadPageResult> result;
    manager_->ReadPage(tab_, {}, result.Function());
    const std::string page = result.Get().text;
    std::vector<std::string> refs;
    size_t line = page.find("- " + start);
    while (line != std::string::npos) {
      const size_t ref = page.find("[ref=", line);
      refs.push_back(page.substr(ref + 5, page.find(']', ref) - ref - 5));
      line = page.find("- " + start, ref);
    }
    EXPECT_FALSE(refs.empty()) << start << " in:\n" << page;
    return refs;
  }
  Pending<ReadElementResult> Start(const std::string& ref,
                                   std::vector<std::string> styles = {}) {
    Pending<ReadElementResult> result;
    ReadElementOptions options;
    options.ref = ref;
    options.styles = std::move(styles);
    options.most_characters = 60;
    manager_->ReadElement(tab_, kAgent, options, result.Function());
    return result;
  }
  // As "rgb(255, 0, 0) <- .price @/shop:4".
  std::string Style(const ReadElementResult& result, const std::string& name) {
    for (const ElementStyle& style : result.element.styles) {
      if (style.name == name) {
        const size_t path = style.at.find('/', 8);
        return style.value + (style.rule.empty() ? "" : " <- " + style.rule) +
               (path == std::string::npos ? "" : " @" + style.at.substr(path)) +
               (style.is_inherited ? " inherited" : "");
      }
    }
    return "none";
  }

  std::string session_;
  std::string tab_;
};

TEST_F(ElementTest, TellsWhichRuleSetsAStyle) {
  Show(R"html(
<style>
body { font-family: serif; margin: 0 }
button { color: blue; padding: 1px 2px;
         border: 3px solid }
.price { color: var(--main); --main: #f00 }
</style>
<button class=price style="position:absolute;left:20px;top:10px;width:100px;
height:50px;box-sizing:border-box">Buy</button>)html");
  const std::string ref = RefsOf("button \"Buy\"").at(0);
  const ReadElementResult result = Start(ref).Get();
  EXPECT_EQ(result.element.state, ElementInTools::State::kFound);
  EXPECT_TRUE(result.element.html.starts_with("<button class=\"price\""))
      << result.element.html;
  EXPECT_EQ(result.element.html.size(), 60u);
  EXPECT_GT(result.element.characters, 100u);
  EXPECT_EQ(Style(result, "color"), "rgb(255, 0, 0) <- .price @/shop:6");
  EXPECT_EQ(Style(result, "left"), "20px <- style");
  EXPECT_EQ(Style(result, "display"), "none") << "nobody has set it";
  ASSERT_TRUE(result.element.box);
  EXPECT_EQ(result.element.box->x, 20);
  EXPECT_EQ(result.element.box->y, 10);
  EXPECT_EQ(result.element.box->width, 100);
  EXPECT_EQ(result.element.box->height, 50);
  EXPECT_EQ(result.element.box->border, (std::array<double, 4>{3, 3, 3, 3}));
  EXPECT_EQ(result.element.box->padding, (std::array<double, 4>{1, 2, 1, 2}));
  const ReadElementResult some = Start(ref, {"display", "color"}).Get();
  EXPECT_EQ(some.element.styles.size(), 2u);
  EXPECT_EQ(Style(some, "display").find("none"), std::string::npos);
}

TEST_F(ElementTest, KnowsTheOrderOfLayersAndTheirShorthands) {
  Show(R"html(
<style>
@layer early, late;
@layer late { h1 { color: blue !important; background-color: blue } }
@layer early { h1 { color: red !important; background-color: red } }
h1 { margin-left: 1px; padding-left: 1px; color: green !important }
.over { margin: 10px; padding: var(--space); --space: 3px }
</style>
<h1 class=over align=center>Shop</h1>)html");
  const std::string ref = RefsOf("heading \"Shop\"").at(0);
  const ReadElementResult result =
      Start(ref, {"color", "background-color", "margin-left", "padding-left",
                  "text-align"})
          .Get();
  EXPECT_EQ(Style(result, "color"), "rgb(255, 0, 0) <- h1 @/shop:5");
  EXPECT_EQ(Style(result, "background-color"), "rgb(0, 0, 255) <- h1 @/shop:4");
  EXPECT_EQ(Style(result, "margin-left"), "10px <- .over @/shop:7");
  EXPECT_EQ(Style(result, "padding-left"), "3px <- .over @/shop:7");
  EXPECT_NE(Style(result, "text-align").find(" <- attributes"),
            std::string::npos)
      << Style(result, "text-align");
  const ReadElementResult all = Start(ref).Get();
  EXPECT_EQ(Style(all, "margin"), "10px <- .over @/shop:7");
  EXPECT_EQ(Style(all, "margin-left"), "none") << "it has no effect";
}

TEST_F(ElementTest, KnowsFilesFramesAndWhatIsAround) {
  server_.SetPage(
      "/inner",
      "<style>button{color:rgb(1,2,3)}</style>"
      "<div "
      "style='visibility:visible;cursor:wait'><button>Inside</button></div>");
  Show("<iframe src=/inner></iframe><iframe src=" +
       server_.UrlOfOtherSite("/inner") + "></iframe>");
  const std::vector<std::string> inside = RefsOf("button \"Inside\"");
  ASSERT_EQ(inside.size(), 2u);
  const ReadElementResult near = Start(inside[0]).Get();
  EXPECT_EQ(Style(near, "color"), "rgb(1, 2, 3) <- button @/inner:1");
  EXPECT_EQ(Style(near, "visibility"), "visible <- style inherited");
  EXPECT_EQ(Style(near, "cursor"), "none") << "buttons have their own";
  EXPECT_EQ(Start(inside[1]).Get().element.state,
            ElementInTools::State::kOutOfReach);
}

TEST_F(ElementTest, ReadsSeveralAtOnce) {
  Show("<style>b{color:red}</style><button>One</button><button>Two</button>");
  const std::string one = RefsOf("button \"One\"").at(0);
  const std::string two = RefsOf("button \"Two\"").at(0);
  std::vector<Pending<ReadElementResult>> results;
  for (int i = 0; i < 20; ++i) {
    results.push_back(Start(i % 2 == 0 ? one : two));
  }
  for (size_t i = 0; i < results.size(); ++i) {
    EXPECT_EQ(results[i].Get().element.html,
              i % 2 == 0 ? "<button>One</button>" : "<button>Two</button>");
  }
}

}  // namespace
}  // namespace t1000
