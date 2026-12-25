// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/protocol.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace t1000 {
namespace {

ApiMessageProblem ReadProblem(const std::string& text) {
  const auto read = ReadApiRequest(text);
  const auto* const problem = std::get_if<ApiMessageProblem>(&read);
  return problem ? *problem : ApiMessageProblem{"none", {"none", "", {}}};
}

template <typename Value>
CommandError Problem(const std::variant<Value, CommandError>& read) {
  const auto* const problem = std::get_if<CommandError>(&read);
  return problem ? *problem : CommandError{"none", "", {}};
}

Json Hello() {
  return {{"versions", {0}}, {"name", "viewer"}, {"kind", "person"}};
}

TEST(ReadApiRequestTest, ReadsRequests) {
  const auto request = std::get<ApiRequest>(ReadApiRequest(
      R"({"jsonrpc": "2.0", "id": "a", "method": "m", "params": {"x": 1}})"));
  EXPECT_EQ(request.id, "a");
  EXPECT_EQ(request.method, "m");
  EXPECT_EQ(request.parameters, Json({{"x", 1}}));
}

TEST(ReadApiRequestTest, NeedsOnlyTheMethod) {
  const auto request = std::get<ApiRequest>(
      ReadApiRequest(R"({"method": "m", "something": "new"})"));
  EXPECT_TRUE(request.id.is_null());
  EXPECT_EQ(request.parameters, Json::object());
}

TEST(ReadApiRequestTest, LeavesTheParametersToTheCommand) {
  const auto request = std::get<ApiRequest>(
      ReadApiRequest(R"({"id": 1, "method": "m", "params": [1]})"));
  EXPECT_EQ(request.parameters, Json({1}));
}

TEST(ReadApiRequestTest, SaysWhatIsWrong) {
  const std::vector<std::pair<const char*, const char*>> wrong = {
      {"", "not-json"},
      {"{", "not-json"},
      {"{} {}", "not-json"},
      {"\"\xff\"", "not-json"},
      {"[]", "bad-message"},
      {R"([{"id": 1, "method": "m"}])", "bad-message"},
      {R"({"id": null, "method": "m"})", "bad-message"},
      {R"({"id": 1.5, "method": "m"})", "bad-message"},
      {R"({"id": {}, "method": "m"})", "bad-message"},
  };
  for (const auto& [text, code] : wrong) {
    const ApiMessageProblem problem = ReadProblem(text);
    EXPECT_EQ(problem.error.code, code) << text;
    EXPECT_TRUE(problem.id.is_null()) << text;
  }
}

// |depth| arrays in each other.
std::string Nested(size_t depth) {
  return std::string(depth, '[') + std::string(depth, ']');
}

TEST(ReadApiRequestTest, RefusesWhatIsNestedTooDeeply) {
  const auto message = [](const std::string& value) {
    return R"({"id": 1, "method": "m", "params": )" + value + "}";
  };
  // The message itself is the first level.
  EXPECT_EQ(ReadProblem(message(Nested(kMaxApiDepth - 1))).error.code, "none");
  const ApiMessageProblem problem = ReadProblem(message(Nested(kMaxApiDepth)));
  EXPECT_EQ(problem.error.code, "bad-message");
  EXPECT_NE(problem.error.message.find("128"), std::string::npos);
}

TEST(ReadApiRequestTest, CountsOnlyWhatIsReallyNested) {
  const std::string brackets(1000, '[');
  for (const std::string& value :
       {'"' + brackets + '"', "\"\\\"" + brackets + '"',
        "[\"\\\\\", \"" + brackets + "\"]",
        "[" + std::string(1000, ' ') + "[], {}, [], {}]"}) {
    EXPECT_EQ(
        ReadProblem(R"({"method": "m", "params": )" + value + "}").error.code,
        "none")
        << value.substr(0, 10);
  }
  std::string row = "[]";
  for (int i = 0; i < 1000; ++i) {
    row += ",[]";
  }
  EXPECT_EQ(
      ReadProblem(R"({"method": "m", "params": [)" + row + "]}").error.code,
      "none");
}

TEST(ReadApiRequestTest, SaysWhichRequestHasNoMethod) {
  for (const char* text : {R"({"id": 7})", R"({"id": 7, "method": 1})"}) {
    const ApiMessageProblem problem = ReadProblem(text);
    EXPECT_EQ(problem.error.code, "bad-message") << text;
    EXPECT_EQ(problem.id, 7) << text;
  }
}

TEST(ReadApiHelloTest, ReadsWhoItIs) {
  Json parameters = Hello();
  auto hello = std::get<ApiHello>(ReadApiHello(parameters));
  EXPECT_EQ(hello.name, "viewer");
  EXPECT_EQ(hello.kind, CallerKind::kPerson);
  parameters.update(
      {{"versions", {7, 0, -1}}, {"kind", "agent"}, {"something", "new"}});
  hello = std::get<ApiHello>(ReadApiHello(parameters));
  EXPECT_EQ(hello.kind, CallerKind::kAgent);
}

TEST(ReadApiHelloTest, SaysWhichParameterIsWrong) {
  const std::vector<std::pair<const char*, Json>> wrong = {
      {"versions", nullptr}, {"versions", 0},
      {"versions", {"0"}},   {"versions", {0, 0.5}},
      {"name", nullptr},     {"name", ""},
      {"name", 1},           {"kind", nullptr},
      {"kind", "robot"},
  };
  for (const auto& [field, value] : wrong) {
    Json parameters = Hello();
    parameters[field] = value;
    const CommandError error = Problem(ReadApiHello(parameters));
    EXPECT_EQ(error.code, "bad-parameters") << field << " " << value;
    EXPECT_EQ(error.details, Json({{"field", field}})) << value;
  }
  EXPECT_EQ(Problem(ReadApiHello(Json::array())).code, "bad-parameters");
}

TEST(ReadApiHelloTest, NamesItsVersionsToAClientWithOthers) {
  for (const Json& versions : {Json::array(), Json::array({1, 2})}) {
    Json parameters = Hello();
    parameters["versions"] = versions;
    const CommandError error = Problem(ReadApiHello(parameters));
    EXPECT_EQ(error.code, "unsupported-version");
    EXPECT_EQ(error.details, Json({{"versions", {0}}}));
  }
}

TEST(ReadApiHelloTokenTest, IsEmptyIfThereIsNone) {
  EXPECT_EQ(ReadApiHelloToken({{"token", "secret"}}), "secret");
  for (const Json& none :
       {Json(), Json::array(), Json::object(), Json{{"token", 1}}}) {
    EXPECT_EQ(ReadApiHelloToken(none), "") << none;
  }
}

TEST(ReadApiSubscriptionTest, ReadsPrefixes) {
  using Prefixes = std::vector<std::string>;
  EXPECT_EQ(
      std::get<Prefixes>(ReadApiSubscription({{"prefixes", {"tab.", ""}}})),
      (Prefixes{"tab.", ""}));
  EXPECT_EQ(
      std::get<Prefixes>(ReadApiSubscription({{"prefixes", Json::array()}})),
      Prefixes{});
  for (const Json& wrong :
       {Json::array(), Json::object(), Json{{"prefixes", "tab."}},
        Json{{"prefixes", {"tab.", 1}}}}) {
    EXPECT_EQ(Problem(ReadApiSubscription(wrong)).code, "bad-parameters")
        << wrong;
  }
}

TEST(DescribeApiHelloTest, HasEverythingTheDocumentPromises) {
  EXPECT_EQ(DescribeApiHello("1.2.3", ApiCallerLabel("viewer", 3)).value,
            Json({{"version", 0},
                  {"unstable", true},
                  {"t1000", "1.2.3"},
                  {"features", {"commands", "events", "pictures", "input"}},
                  {"caller", "viewer #3"}}));
}

TEST(ApiAnswerTest, HasTheResultOrTheError) {
  CommandResult result;
  result.value = {{"tab", "t-1"}};
  EXPECT_EQ(*ParseJson(ApiAnswer("a", result)),
            Json({{"jsonrpc", "2.0"}, {"id", "a"}, {"result", result.value}}));
  EXPECT_EQ(*ParseJson(ApiAnswer(7, Failed("closed", "Gone."))),
            Json({{"jsonrpc", "2.0"},
                  {"id", 7},
                  {"error",
                   {{"code", -32000},
                    {"message", "Gone."},
                    {"data", {{"code", "closed"}}}}}}));
  EXPECT_EQ((*ParseJson(
                ApiAnswer({}, Failed("a", "B.", {{"x", 1}}))))["error"]["data"],
            Json({{"code", "a"}, {"details", {{"x", 1}}}}));
}

TEST(ApiEventTest, HasNameAndData) {
  EXPECT_EQ(*ParseJson(ApiEvent({"tab.crashed", {{"tab", "t-1"}}})),
            Json({{"jsonrpc", "2.0"},
                  {"method", "event"},
                  {"params",
                   {{"name", "tab.crashed"}, {"data", {{"tab", "t-1"}}}}}}));
}

TEST(ApiErrorNumberTest, FollowsJsonRpc) {
  EXPECT_EQ(ApiErrorNumber("not-json"), -32700);
  EXPECT_EQ(ApiErrorNumber("bad-message"), -32600);
  EXPECT_EQ(ApiErrorNumber("unknown-command"), -32601);
  EXPECT_EQ(ApiErrorNumber("bad-parameters"), -32602);
  EXPECT_EQ(ApiErrorNumber("too-long"), -32000);
}

TEST(ApiMessageTooLongTest, NamesTheLimit) {
  EXPECT_NE(ApiMessageTooLong(65536).message.find("65536"), std::string::npos);
}

}  // namespace
}  // namespace t1000
