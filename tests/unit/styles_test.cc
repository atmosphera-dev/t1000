// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/styles.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace t1000 {
namespace {

using Strings = std::vector<std::string>;

// A declaration in line |line| of its sheet, from 0.
Json Property(const std::string& name,
              const std::string& value,
              int line = 0,
              bool is_important = false) {
  return {{"name", name},
          {"value", value},
          {"text", name + ": " + value},
          {"important", is_important},
          {"parsedOk", true},
          {"range", {{"startLine", line}}}};
}

// Always lists: braces around a single one would copy it.
Json List(const std::vector<Json>& items) {
  return Json(items);
}

Json Rule(const std::string& selector,
          const std::vector<Json>& properties,
          const std::string& origin = "regular") {
  return {{"rule",
           {{"origin", origin},
            {"styleSheetId", "S"},
            {"selectorList", {{"text", selector}}},
            {"style", {{"cssProperties", List(properties)}}}}}};
}

class FindStylesTest : public testing::Test {
 protected:
  // As "color: red <- .a @http://a/x.css:12".
  Strings Find(const Json& matched,
               const Strings& wanted = {},
               const Json& computed = Json::array()) const {
    Strings found;
    for (const ElementStyle& style :
         FindStyles(matched, {{"computedStyle", computed}}, sheets_, wanted)) {
      found.push_back(style.name + ": " + style.value +
                      (style.rule.empty() ? "" : " <- " + style.rule) +
                      (style.at.empty() ? "" : " @" + style.at) +
                      (style.is_inherited ? " inherited" : ""));
    }
    return found;
  }

  StyleSheets sheets_ = {{"S", {"http://a/x.css", 10}}};
};

TEST_F(FindStylesTest, TellsWhichRuleCounts) {
  const Json matched = {
      {"matchedCSSRules",
       {Rule("p", {Property("display", "block")}, "user-agent"),
        Rule("p", {Property("color", "blue", 1), Property("margin", "0", 2)}),
        Rule(".price", {Property("color", "red", 5)})}}};
  EXPECT_EQ(Find(matched), (Strings{"color: red <- .price @http://a/x.css:16",
                                    "margin: 0 <- p @http://a/x.css:13"}));
}

TEST_F(FindStylesTest, TheElementsOwnStyleBeatsRulesThatAreNotImportant) {
  const Json matched = {
      {"attributesStyle",
       {{"cssProperties", List({Property("width", "10px")})}}},
      {"inlineStyle",
       {{"cssProperties",
         {Property("color", "green"), Property("top", "1px")}}}},
      {"matchedCSSRules",
       {Rule("a", {Property("color", "red", 0, true)}),
        Rule("b", {Property("color", "blue"), Property("top", "2px")})}}};
  EXPECT_EQ(Find(matched),
            (Strings{"color: red <- a @http://a/x.css:11", "top: 1px <- style",
                     "width: 10px <- attributes"}));
}

TEST_F(FindStylesTest, TakesFromAroundOnlyWhatIsInherited) {
  const Json matched = {
      {"matchedCSSRules", List({Rule("p", {Property("color", "red")})})},
      {"inherited",
       {{{"matchedCSSRules", List({Rule("div", {Property("font-size", "20px"),
                                                Property("color", "blue"),
                                                Property("margin", "9px")})})}},
        {{"matchedCSSRules",
          List({Rule("body", {Property("font-size", "10px"),
                              Property("cursor", "wait")})})}}}}};
  EXPECT_EQ(Find(matched),
            (Strings{"color: red <- p @http://a/x.css:11",
                     "cursor: wait <- body @http://a/x.css:11 inherited",
                     "font-size: 20px <- div @http://a/x.css:11 inherited"}));
}

TEST_F(FindStylesTest, TheBrowsersOwnRulesStopInheritance) {
  Json without_text = Property("cursor", "default");
  without_text.erase("text");
  const Json matched = {
      {"matchedCSSRules", List({Rule("button", {without_text}, "user-agent")})},
      {"inherited",
       List({{{"matchedCSSRules",
               List({Rule("div", {Property("cursor", "wait"),
                                  Property("color", "red")})})}}})}};
  EXPECT_EQ(Find(matched),
            (Strings{"color: red <- div @http://a/x.css:11 inherited"}));
  EXPECT_EQ(Find(matched, {"cursor"}), (Strings{"cursor: default"}));
}

TEST_F(FindStylesTest, LayersCountTheOtherWayRoundIfItIsImportant) {
  const auto in_layer = [](const std::string& layer, int line) {
    Json made = Rule("." + layer, {Property("color", layer, line, true),
                                   Property("top", layer, line)});
    if (layer != "none") {
      made["rule"]["layers"] = List({{{"text", layer}}});
    }
    return made;
  };
  Json matched = {
      {"matchedCSSRules", {in_layer("early", 1), in_layer("late", 2)}}};
  EXPECT_EQ(Find(matched), (Strings{"color: early <- .early @http://a/x.css:12",
                                    "top: late <- .late @http://a/x.css:13"}));
  matched["matchedCSSRules"].push_back(in_layer("none", 3));
  EXPECT_EQ(Find(matched), (Strings{"color: early <- .early @http://a/x.css:12",
                                    "top: none <- .none @http://a/x.css:14"}));
  matched["inlineStyle"] = {
      {"cssProperties", List({Property("color", "own", 0, true)})}};
  EXPECT_EQ(Find(matched, {"color"}), Strings{"color: own <- style"});
}

TEST_F(FindStylesTest, EachLayerWithoutANameIsOneOfItsOwn) {
  const auto in_layer = [](const std::string& selector, int line) {
    Json made = Rule(selector, {Property("color", selector, line, true)});
    made["rule"]["layers"] = List({{{"text", ""},
                                    {"styleSheetId", "S"},
                                    {"range", {{"startLine", line}}}}});
    return made;
  };
  EXPECT_EQ(
      Find({{"matchedCSSRules", {in_layer("one", 1), in_layer("two", 2)}}}),
      Strings{"color: one <- one @http://a/x.css:12"});
}

TEST_F(FindStylesTest, AttributesBeatOnlyTheBrowser) {
  Json width = Property("width", "100px");
  width.erase("text");  // The browser gives them none.
  Json matched = {
      {"attributesStyle", {{"cssProperties", List({width})}}},
      {"matchedCSSRules", List({Rule("img", {width}, "user-agent")})}};
  EXPECT_EQ(Find(matched), Strings{"width: 100px <- attributes"});
  matched["matchedCSSRules"].push_back(Rule("img", {Property("width", "9px")}));
  EXPECT_EQ(Find(matched), Strings{"width: 9px <- img @http://a/x.css:11"});
}

// A declaration as the browser has it for "margin: 10px", with all that comes
// of it.
std::vector<Json> Margin(const std::string& value,
                         int line,
                         bool is_known = true) {
  std::vector<Json> properties = {Property("margin", value, line)};
  for (const char* side : {"margin-left", "margin-top"}) {
    const Json part = {{"name", side}, {"value", is_known ? value : ""}};
    if (is_known) {
      properties[0]["longhandProperties"].push_back(part);
    }
    properties.push_back(part);
  }
  return properties;
}

TEST_F(FindStylesTest, AShorthandSetsItsParts) {
  Json matched = {{"matchedCSSRules",
                   {Rule(".base", {Property("margin-left", "1px", 1)}),
                    Rule(".over", Margin("10px", 2))}}};
  EXPECT_EQ(Find(matched), Strings{"margin: 10px <- .over @http://a/x.css:13"});
  EXPECT_EQ(Find(matched, {"margin-left"}),
            Strings{"margin-left: 10px <- .over @http://a/x.css:13"});
  // A part that is important stays, and so does one that comes later.
  matched["matchedCSSRules"][0] =
      Rule(".base", {Property("margin-left", "1px", 1, true)});
  EXPECT_EQ(Find(matched),
            (Strings{"margin: 10px <- .over @http://a/x.css:13",
                     "margin-left: 1px <- .base @http://a/x.css:12"}));
  matched["matchedCSSRules"].push_back(
      Rule(".last", {Property("margin-top", "2px", 3)}));
  EXPECT_EQ(Find(matched),
            (Strings{"margin-left: 1px <- .base @http://a/x.css:12",
                     "margin-top: 2px <- .last @http://a/x.css:14"}))
      << "nothing is left of the shorthand";
}

TEST_F(FindStylesTest, AShorthandWithAVariableSetsItsPartsToo) {
  std::vector<Json> both = Margin("var(--m)", 2, false);
  both.insert(both.begin(), Property("--m", "3px", 1));
  both.push_back({{"name", "--m"}, {"value", "3px"}});
  both.push_back(Property("color", "red", 4));
  both.push_back({{"name", "color"}, {"value", "red"}});
  const Json matched = {{"matchedCSSRules",
                         {Rule(".base", {Property("margin-left", "1px", 1)}),
                          Rule(".over", both)}}};
  const Json computed = List({{{"name", "margin-left"}, {"value", "3px"}}});
  EXPECT_EQ(Find(matched, {"margin-left"}, computed),
            Strings{"margin-left: 3px <- .over @http://a/x.css:13"});
  EXPECT_EQ(Find(matched, {}, computed),
            (Strings{"color: red <- .over @http://a/x.css:15",
                     "margin: var(--m) <- .over @http://a/x.css:13"}));
}

// The browser does not say which shorthand with a variable set which part.
TEST_F(FindStylesTest, OfTwoShorthandsTheStrongerSetsTheParts) {
  const auto margin = [](int line, bool is_important) {
    return Property("margin", "var(--m)", line, is_important);
  };
  const Json part = {{"name", "margin-left"}, {"value", ""}};
  const auto with = [](std::vector<Json> properties) {
    return Json{{"matchedCSSRules", List({Rule("p", properties)})}};
  };
  EXPECT_EQ(
      Find(with({margin(1, true), margin(2, false), part}), {"margin-left"}),
      Strings{"margin-left: var(--m) <- p @http://a/x.css:12"});
  EXPECT_EQ(
      Find(with({margin(1, false), margin(2, false), part}), {"margin-left"}),
      Strings{"margin-left: var(--m) <- p @http://a/x.css:13"});
  // Written out before it or after it.
  EXPECT_EQ(
      Find(with({Property("margin-left", "1px", 1), margin(2, false), part}),
           {"margin-left"}),
      Strings{"margin-left: var(--m) <- p @http://a/x.css:13"});
  EXPECT_EQ(
      Find(with({margin(1, false), Property("margin-left", "1px", 2), part}),
           {"margin-left"}),
      Strings{"margin-left: 1px <- p @http://a/x.css:13"});
}

TEST_F(FindStylesTest, KnowsWhatVariablesInShorthandsSet) {
  const auto winner_of = [this](const std::vector<std::string>& shorthands,
                                const std::string& part) {
    std::vector<Json> properties;
    int line = 0;
    for (const std::string& name : shorthands) {
      properties.push_back(Property(name, name, ++line));
    }
    properties.push_back({{"name", part}, {"value", ""}});
    return Find({{"matchedCSSRules", List({Rule("p", properties)})}}, {part})
        .at(0);
  };
  EXPECT_NE(winner_of({"border-radius", "border"}, "border-top-left-radius")
                .find(": border-radius"),
            std::string::npos);
  EXPECT_NE(winner_of({"border-color", "font"}, "border-top-color")
                .find(": border-color"),
            std::string::npos);
  EXPECT_NE(winner_of({"font", "border"}, "line-height").find(": font"),
            std::string::npos);
  EXPECT_NE(winner_of({"overflow", "gap"}, "overflow-x").find(": overflow"),
            std::string::npos);
  // These only have such a name.
  for (const auto& [name, other] : {std::pair("overflow-wrap", "overflow"),
                                    std::pair("border-spacing", "border"),
                                    std::pair("outline-offset", "outline")}) {
    EXPECT_NE(winner_of({name, other}, name).find(std::string(": ") + name),
              std::string::npos)
        << name;
  }
  EXPECT_NE(winner_of({"inset", "gap"}, "top").find(": inset"),
            std::string::npos);
  EXPECT_NE(winner_of({"inset", "gap"}, "row-gap").find(": gap"),
            std::string::npos);
}

TEST_F(FindStylesTest, LogicalNamesSetTheSameAsPhysicalOnes) {
  const auto left = [this](const std::string& logical, const Json& computed) {
    const Json matched = {
        {"matchedCSSRules",
         {Rule(".physical", {Property("margin-left", "10px", 1)}),
          Rule(".logical", {Property(logical, "20px", 2)})}}};
    const std::string found = Find(matched, {"margin-left"}, computed).at(0);
    return found.find(".logical") != std::string::npos;
  };
  const auto directions = [](const char* mode, const char* direction) {
    return Json{{{"name", "writing-mode"}, {"value", mode}},
                {{"name", "direction"}, {"value", direction}}};
  };
  const Json ltr = directions("horizontal-tb", "ltr");
  const Json rtl = directions("horizontal-tb", "rtl");
  EXPECT_TRUE(left("margin-inline-start", ltr));
  EXPECT_FALSE(left("margin-inline-end", ltr));
  EXPECT_FALSE(left("margin-inline-start", rtl));
  EXPECT_TRUE(left("margin-inline-end", rtl));
  EXPECT_TRUE(left("margin-block-end", directions("vertical-rl", "ltr")));
  EXPECT_TRUE(left("margin-block-start", directions("vertical-lr", "ltr")));
  EXPECT_FALSE(left("margin-inline-start", directions("vertical-lr", "ltr")));

  // What the page has made up is no such name.
  const Json own = {
      {"matchedCSSRules",
       List({Rule("p", {Property("--a-width", "1px", 1),
                        Property("--a-inline-size", "2px", 2)})})}};
  EXPECT_NE(Find(own, {"--a-width"}, ltr).at(0).find("1px"), std::string::npos);

  // They keep their names in the list.
  const Json size = {
      {"matchedCSSRules",
       List({Rule(
           "p", {Property("width", "1px", 1), Property("inline-size", "2px", 2),
                 Property("inset-inline-start", "3px", 3),
                 Property("border-start-end-radius", "4px", 4)})})}};
  EXPECT_EQ(Find(size, {}, ltr),
            (Strings{"border-start-end-radius: 4px <- p @http://a/x.css:15",
                     "inset-inline-start: 3px <- p @http://a/x.css:14",
                     "inline-size: 2px <- p @http://a/x.css:13"}));
  EXPECT_EQ(Find(size, {"left", "border-top-right-radius"}, ltr),
            (Strings{"left: 3px <- p @http://a/x.css:14",
                     "border-top-right-radius: 4px <- p @http://a/x.css:15"}));
}

TEST_F(FindStylesTest, AVariableMayBeRegisteredAsNotInherited) {
  const Json around = {
      {"matchedCSSRules",
       List({Rule("body", {Property("--gap", "1px"), Property("--edge", "2px"),
                           Property("--free", "3px")})})}};
  const Json matched = {
      {"inherited", List({around})},
      {"cssPropertyRegistrations",
       List({{{"propertyName", "--gap"}, {"inherits", false}},
             {{"propertyName", "--free"}, {"inherits", true}}})},
      {"cssPropertyRules",
       List({{{"propertyName", {{"text", "--edge"}}},
              {"style",
               {{"cssProperties",
                 List({{{"name", "inherits"}, {"value", "false"}}})}}}}})}};
  EXPECT_EQ(Find(matched, {"--gap", "--edge", "--free"}),
            (Strings{"--gap: ", "--edge: ",
                     "--free: 3px <- body @http://a/x.css:11 inherited"}));
}

TEST_F(FindStylesTest, InheritsAShorthandWithItsParts) {
  Json font = Property("font", "12px serif", 1);
  font["longhandProperties"] = {{{"name", "font-size"}, {"value", "12px"}},
                                {{"name", "font-family"}, {"value", "serif"}}};
  const Json around = {
      {"matchedCSSRules",
       List({Rule("body", {font, Property("text-orientation", "upright", 2),
                           Property("text-overflow", "clip", 3)})})}};
  const Json matched = {
      {"matchedCSSRules", List({Rule("p", {Property("font-size", "9px")})})},
      {"inherited", List({around})}};
  EXPECT_EQ(Find(matched),
            (Strings{"font: 12px serif <- body @http://a/x.css:12 inherited",
                     "font-size: 9px <- p @http://a/x.css:11",
                     "text-orientation: upright <- body @http://a/x.css:13 "
                     "inherited"}));
}

TEST_F(FindStylesTest, TellsValuesAsTheyAreNow) {
  const Json matched = {
      {"matchedCSSRules", List({Rule("p", {Property("--main", "red"),
                                           Property("color", "var(--main)"),
                                           Property("margin", "1em")})})}};
  const Json computed = {{{"name", "color"}, {"value", "rgb(255, 0, 0)"}},
                         {{"name", "display"}, {"value", "block"}}};
  EXPECT_EQ(Find(matched, {}, computed),
            (Strings{"color: rgb(255, 0, 0) <- p @http://a/x.css:11",
                     "margin: 1em <- p @http://a/x.css:11"}));
  EXPECT_EQ(Find(matched, {"display", "color", "--main", "nothing"}, computed),
            (Strings{"display: block",
                     "color: rgb(255, 0, 0) <- p @http://a/x.css:11",
                     "--main: red <- p @http://a/x.css:11", "nothing: "}));
}

TEST_F(FindStylesTest, LeavesOutWhatDoesNotCount) {
  Json disabled = Property("a", "1");
  disabled["disabled"] = true;
  Json wrong = Property("b", "1");
  wrong["parsedOk"] = false;
  Json part = Property("c", "1");
  part.erase("text");
  EXPECT_EQ(
      Find({{"matchedCSSRules", List({Rule("p", {disabled, wrong, part})})}}),
      Strings{});
  sheets_.clear();  // One that a script has made.
  EXPECT_EQ(
      Find({{"matchedCSSRules", List({Rule("p", {Property("d", "1")})})}}),
      (Strings{"d: 1 <- p"}));
}

TEST_F(FindStylesTest, StandsStrangeAnswers) {
  EXPECT_EQ(Find(Json::object()), Strings{});
  EXPECT_EQ(Find({{"matchedCSSRules", {5, {{"rule", 5}}}},
                  {"inherited", {5}},
                  {"inlineStyle", {{"cssProperties", {5}}}}},
                 {"x"}, {5}),
            (Strings{"x: "}));
}

}  // namespace
}  // namespace t1000
