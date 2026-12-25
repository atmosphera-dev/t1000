// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/schema.h"

#include <gtest/gtest.h>

#include <string>

namespace t1000 {
namespace {

Json WithProperty(const Json& property) {
  return {{"type", "object"},
          {"properties", {{"p", property}}},
          {"additionalProperties", false}};
}

// Every feature there is.
Json FullSchema() {
  return *ParseJson(R"({
    "type": "object",
    "properties": {
      "kind": {"type": "string", "enum": ["a", "b"], "description": "Kind."},
      "count": {"type": "integer", "minimum": -2, "maximum": 5},
      "text": {"type": "string"},
      "on": {"type": "boolean"}
    },
    "required": ["text"],
    "additionalProperties": false
  })");
}

std::string Problem(const Json& parameters) {
  const auto problem = FindParameterProblem(FullSchema(), parameters);
  return problem ? problem->field + ": " + problem->message : "";
}

TEST(FindSchemaProblemTest, AcceptsWhatItSupports) {
  EXPECT_EQ(FindSchemaProblem(FullSchema()), std::nullopt);
  EXPECT_EQ(FindSchemaProblem(WithProperty({{"type", "boolean"}})),
            std::nullopt);
}

TEST(FindSchemaProblemTest, RefusesEverythingElse) {
  for (const char* schema : {
           "null",
           "[]",
           "{}",
           R"({"type":"array"})",
           R"({"type":"object"})",
           R"({"type":"object","additionalProperties":false})",
           R"({"type":"object","additionalProperties":false,"properties":[]})",
           R"({"type":"object","properties":{}})",
           R"({"type":"object","properties":{},"additionalProperties":true})",
           R"({"type":"object","properties":{},"additionalProperties":false,
               "required":"a"})",
           R"({"type":"object","properties":{},"additionalProperties":false,
               "required":[1]})",
           R"({"type":"object","properties":{},"additionalProperties":false,
               "required":["a"]})",
           R"({"type":"object","properties":{},"additionalProperties":false,
               "oneOf":[]})",
       }) {
    EXPECT_TRUE(FindSchemaProblem(*ParseJson(schema))) << schema;
  }
}

TEST(FindSchemaProblemTest, RefusesUnsupportedProperties) {
  for (const char* property : {
           "true",
           "{}",
           R"({"type":"number"})",
           R"({"type":["string","integer"]})",
           R"({"type":"object","properties":{}})",
           R"({"type":"string","pattern":"a"})",
           R"({"type":"string","description":1})",
           R"({"type":"string","enum":[]})",
           R"({"type":"string","enum":[1]})",
           R"({"type":"string","enum":"a"})",
           R"({"type":"integer","enum":["a"]})",
           R"({"type":"string","minimum":1})",
           R"({"type":"integer","minimum":1.5})",
           R"({"type":"integer","maximum":"1"})",
       }) {
    const auto problem = FindSchemaProblem(WithProperty(*ParseJson(property)));
    ASSERT_TRUE(problem) << property;
    EXPECT_NE(problem->find("\"p\""), std::string::npos) << *problem;
  }
}

TEST(FindParameterProblemTest, AcceptsWhatTheSchemaAllows) {
  EXPECT_EQ(Problem({{"text", ""}}), "");
  EXPECT_EQ(
      Problem({{"text", "x"}, {"kind", "b"}, {"count", -2}, {"on", true}}), "");
  EXPECT_EQ(Problem({{"text", "x"}, {"count", 5}}), "");
}

TEST(FindParameterProblemTest, NamesTheFieldThatIsWrong) {
  EXPECT_EQ(Problem(Json::array()), ": The parameters must be a JSON object.");
  EXPECT_EQ(Problem({{"text", "x"}, {"tex", 1}}),
            "tex: There is no parameter \"tex\". This command takes: count, "
            "kind, on, text.");
  EXPECT_EQ(Problem(Json::object()),
            "text: The parameter \"text\" is missing.");
  EXPECT_EQ(Problem({{"text", nullptr}}),
            "text: The parameter \"text\" must be a string.");
  EXPECT_EQ(Problem({{"text", "x"}, {"count", "1"}}),
            "count: The parameter \"count\" must be an integer.");
  EXPECT_EQ(Problem({{"text", "x"}, {"count", 1.5}}),
            "count: The parameter \"count\" must be an integer.");
  EXPECT_EQ(Problem({{"text", "x"}, {"on", 0}}),
            "on: The parameter \"on\" must be a boolean.");
  EXPECT_EQ(Problem({{"text", "x"}, {"kind", "c"}}),
            "kind: The parameter \"kind\" must be one of [\"a\",\"b\"].");
  EXPECT_EQ(Problem({{"text", "x"}, {"count", -3}}),
            "count: The parameter \"count\" must be at least -2.");
  EXPECT_EQ(Problem({{"text", "x"}, {"count", 6}}),
            "count: The parameter \"count\" must be at most 5.");
}

TEST(FindParameterProblemTest, LooksIntoListsOfObjects) {
  const Json schema =
      WithProperty({{"type", "array"},
                    {"description", "Files."},
                    {"items", *ParseJson(R"({"type":"object","properties":{
           "name":{"type":"string"},"size":{"type":"integer"}},
           "required":["name"],"additionalProperties":false})")}});
  EXPECT_EQ(FindSchemaProblem(schema), std::nullopt);
  const std::string name = schema["properties"].items().begin().key();
  const auto problem = [&](const Json& value) {
    const auto found = FindParameterProblem(schema, {{name, value}});
    return found ? found->message : "";
  };
  EXPECT_EQ(problem(Json::array()), "");
  EXPECT_EQ(problem(Json::array({{{"name", "a"}}, {{"name", "b"}}})), "");
  EXPECT_EQ(problem("a"),
            "The parameter \"" + name + "\" must be a list of objects.");
  EXPECT_EQ(problem(Json::array({{{"name", "a"}}, {{"size", 1}}})),
            "The parameter \"" + name +
                "\" is wrong in item 2: The parameter \"name\" is missing.");
  EXPECT_EQ(problem(Json::array({1})),
            "The parameter \"" + name +
                "\" is wrong in item 1: It must be an object.");
  Json odd = schema;
  odd["properties"][name]["items"] = *ParseJson(
      R"({"type":"object","properties":{"":{"type":"string"}},
          "required":[""],"additionalProperties":false})");
  const auto missing =
      FindParameterProblem(odd, {{name, Json::array({Json::object()})}});
  ASSERT_TRUE(missing);
  EXPECT_EQ(missing->message, "The parameter \"" + name +
                                  "\" is wrong in item 1: The parameter \"\" "
                                  "is missing.");
  Json given = {{name, Json::array({{{"name", "a"}, {"size", 2.0}}})}};
  MakeWholeNumbersIntegers(schema, given);
  EXPECT_TRUE(given[name][0]["size"].is_number_integer());
}

TEST(FindSchemaProblemTest, RefusesListsOfAnythingElse) {
  for (const char* property :
       {R"({"type":"array"})", R"({"type":"array","items":{"type":"string"}})",
        R"({"type":"string","items":{}})"}) {
    EXPECT_TRUE(FindSchemaProblem(WithProperty(*ParseJson(property))))
        << property;
  }
}

TEST(MakeWholeNumbersIntegersTest, OnlyWhereTheSchemaAsksForIntegers) {
  Json parameters =
      *ParseJson(R"({"count": 4.0, "text": 4.0, "kind": "a", "other": 4.0})");
  MakeWholeNumbersIntegers(FullSchema(), parameters);
  EXPECT_EQ(ToText(parameters),
            R"({"count":4,"kind":"a","other":4.0,"text":4.0})");
  for (const char* same : {"4.5", "1e300", "-1e300", "\"4\"", "null", "-7"}) {
    parameters = {{"count", *ParseJson(same)}};
    MakeWholeNumbersIntegers(FullSchema(), parameters);
    EXPECT_EQ(parameters["count"], *ParseJson(same)) << same;
  }
  parameters = {{"count", *ParseJson("9223372036854775808.0")}};
  MakeWholeNumbersIntegers(FullSchema(), parameters);
  EXPECT_EQ(ToText(parameters), R"({"count":9223372036854775808})");
  parameters = Json::array({4.0});
  MakeWholeNumbersIntegers(FullSchema(), parameters);
  EXPECT_EQ(ToText(parameters), "[4.0]");
}

TEST(FindParameterProblemTest, SaysWhenACommandTakesNoParameters) {
  Json schema = WithProperty({});
  schema["properties"] = Json::object();
  const auto problem = FindParameterProblem(schema, {{"a", 1}});
  ASSERT_TRUE(problem);
  EXPECT_EQ(problem->message,
            "There is no parameter \"a\". This command takes none.");
}

TEST(FindParameterProblemTest, ComparesIntegersOfAnySize) {
  // From C++ code these limits are signed; from JSON text, 2^64-1 is not.
  const Json schema =
      WithProperty({{"type", "integer"}, {"maximum", 2147483647}});
  EXPECT_TRUE(
      FindParameterProblem(schema, *ParseJson("{\"p\":18446744073709551615}")));
  EXPECT_TRUE(FindParameterProblem(schema, *ParseJson("{\"p\":2147483648}")));
  EXPECT_FALSE(FindParameterProblem(schema, *ParseJson("{\"p\":2147483647}")));
  EXPECT_FALSE(
      FindParameterProblem(schema, *ParseJson("{\"p\":-9223372036854775808}")));
}

}  // namespace
}  // namespace t1000
