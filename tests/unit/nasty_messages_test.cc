// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A page decides what much of a message of its developer tools says. Nothing of
// that may end T1000.
#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "devtools/arrivals.h"
#include "devtools/console.h"
#include "devtools/dialogs.h"
#include "devtools/element.h"
#include "devtools/element_reader.h"
#include "devtools/listening.h"
#include "devtools/login.h"
#include "devtools/measures.h"
#include "devtools/network.h"
#include "devtools/page_loads.h"
#include "devtools/remote_value.h"
#include "devtools/script.h"
#include "fake_tools.h"

namespace t1000 {
namespace {

Json Nested(size_t depth) {
  Json json = Json::array();
  for (size_t i = 0; i < depth; ++i) {
    json = Json::array({std::move(json)});
  }
  return json;
}

const std::vector<Json>& NastyValues() {
  static const std::vector<Json> kValues = {
      nullptr,
      true,
      -1,
      0.5,
      1e300,
      -1e300,
      std::numeric_limits<int32_t>::max(),
      std::numeric_limits<int32_t>::min(),
      std::numeric_limits<int64_t>::max(),
      std::numeric_limits<int64_t>::min(),
      std::numeric_limits<uint64_t>::max(),
      "",
      "99999999999999999999",
      "%s%d%i%f%o%O%c%%%",
      "Error\n    at page.run:99999999999999999999:99999999999999999999",
      "half a \xF0\x9F character",
      std::string("a\0b", 3),
      Json::array(),
      Json::array({nullptr, 5, "x", Json::array(), Json::object()}),
      Json::object(),
      {{"type", 5}, {"id", Json::array()}, {"value", Json::object()}},
      Nested(400)};
  return kValues;
}

// The places of all values in |json|, also that of itself.
void FindPlaces(const Json& json,
                const Json::json_pointer& place,
                std::vector<Json::json_pointer>& places) {
  places.push_back(place);
  if (json.is_object()) {
    for (const auto& [name, value] : json.items()) {
      FindPlaces(value, place / name, places);
    }
  } else if (json.is_array()) {
    for (size_t i = 0; i < json.size(); ++i) {
      FindPlaces(json[i], place / i, places);
    }
  }
}

// Calls |check| with each value in |json| replaced by each of the nasty ones,
// one at a time, and with each one missing.
void ForEachNasty(const Json& json,
                  const std::function<void(const Json&)>& check) {
  std::vector<Json::json_pointer> places;
  FindPlaces(json, Json::json_pointer(), places);
  for (const Json::json_pointer& place : places) {
    const auto try_it = [&](const Json& nasty) {
      try {
        check(nasty);
      } catch (const std::exception& error) {
        ADD_FAILURE() << "at \"" << place.to_string() << "\": " << error.what()
                      << "\n"
                      << ToText(nasty).substr(0, 300);
      }
    };
    for (const Json& value : NastyValues()) {
      Json nasty = json;
      nasty[place] = value;
      try_it(nasty);
    }
    if (!place.empty()) {
      Json nasty = json;
      Json& parent = nasty[place.parent_pointer()];
      if (parent.is_object()) {
        parent.erase(place.back());
        try_it(nasty);
      }
    }
  }
}

struct Told {
  std::string method;
  Json parameters;
};

// One of each kind that somebody here reads.
std::vector<Told> Events() {
  const Json object = Json::parse(R"json({"type": "object", "objectId": "O",
      "description": "Map(1)", "preview": {
  "type" : "object",
           "subtype" : "map",
                       "description" : "Map(1)",
                                       "overflow" : true,
                                                    "properties"
      : [ {"name" : "size", "type" : "number", "value" : "1"} ],
        "entries" : [ {
          "key" : {"type" : "string", "description" : "a"},
          "value" : {
            "type" : "object",
            "description" : "Object",
            "overflow" : false,
            "properties" : []
          }
        } ]}})json");
  const Json format = {{"type", "string"}, {"value", "%s %d %i %f %o %c"}};
  const Json number = {{"type", "number"}, {"value", 5}};
  const Json stack = Json::parse(R"({"callFrames": [
      {"url": "http://a/", "lineNumber": 1, "columnNumber": 2}]})");
  const Json request = Json::parse(R"({"requestId": "R", "loaderId": "L",
      "type": "Document", "timestamp": 1.5, "wallTime": 1000,
      "redirectHasExtraInfo": true,
      "request": {"url": "http://a/", "method": "GET",
                  "headers": {"Cookie": "a=1; b=2"}}})");
  const Json response = Json::parse(R"({"url": "http://a/", "status": 200,
      "mimeType": "text/html", "fromDiskCache": false,
      "headers": {"Set-Cookie": "a=1"}})");
  Json redirect = request;
  redirect["redirectResponse"] = response;
  return {
      {"Runtime.consoleAPICalled",
       {{"type", "log"},
        {"timestamp", 1000.5},
        {"args", {format, object, number, number, object, format}},
        {"stackTrace", stack}}},
      {"Runtime.exceptionThrown",
       {{"timestamp", 1000.5},
        {"exceptionDetails",
         {{"text", "Uncaught"},
          {"url", "http://a/"},
          {"lineNumber", 1},
          {"columnNumber", 2},
          {"stackTrace", stack},
          {"exception",
           {{"type", "object"},
            {"subtype", "error"},
            {"description", "Error: x\n    at f (http://a/:1:2)"}}}}}}},
      {"Log.entryAdded",
       {{"entry",
         {{"level", "error"},
          {"text", "x"},
          {"timestamp", 1000.5},
          {"url", "http://a/"},
          {"lineNumber", 3}}}}},
      {"Runtime.executionContextCreated",
       {{"context", {{"auxData", {{"isDefault", true}, {"frameId", "F"}}}}}}},
      {"Page.frameStartedNavigating",
       {{"frameId", "F"},
        {"loaderId", "L"},
        {"navigationType", "reload"},
        {"url", "http://a/"}}},
      {"Page.frameNavigated",
       {{"type", "Navigation"},
        {"frame", {{"id", "F"}, {"loaderId", "L"}, {"url", "http://a/"}}}}},
      {"Page.javascriptDialogOpening",
       {{"frameId", "F"}, {"type", "confirm"}, {"message", "Buy?"}}},
      {"Page.javascriptDialogClosed", {{"frameId", "F"}, {"result", true}}},
      {"Network.requestWillBeSent", request},
      {"Network.requestWillBeSentExtraInfo",
       {{"requestId", "R"}, {"headers", {{"Cookie", "a=1"}}}}},
      {"Network.requestWillBeSent", redirect},
      {"Network.responseReceivedExtraInfo",
       {{"requestId", "R"},
        {"statusCode", 200},
        {"headers", {{"Set-Cookie", "a=1"}}}}},
      {"Network.responseReceived",
       {{"requestId", "R"}, {"response", response}}},
      {"Network.requestServedFromCache", {{"requestId", "R"}}},
      {"Network.loadingFinished",
       {{"requestId", "R"}, {"timestamp", 2.5}, {"encodedDataLength", 9}}},
      {"Network.loadingFailed",
       {{"requestId", "R"},
        {"timestamp", 2.5},
        {"errorText", "net::ERR"},
        {"blockedReason", "csp"},
        {"canceled", true}}},
      {"Network.webSocketCreated", {{"requestId", "W"}, {"url", "ws://a/"}}},
      {"Network.webSocketWillSendHandshakeRequest",
       {{"requestId", "W"},
        {"timestamp", 1.5},
        {"wallTime", 1000},
        {"request", {{"headers", {{"Origin", "http://a"}}}}}}},
      {"Network.webSocketHandshakeResponseReceived",
       {{"requestId", "W"}, {"response", response}}}};
}

// Gives the readers an ordinary page, but one of its events is nasty.
template <typename Hear>
void TellNastyPages(const std::function<Hear()>& start) {
  const std::vector<Told> events = Events();
  for (size_t bad = 0; bad < events.size(); ++bad) {
    SCOPED_TRACE(events[bad].method);
    ForEachNasty(events[bad].parameters, [&](const Json& nasty) {
      Hear hear = start();
      for (size_t i = 0; i < events.size(); ++i) {
        hear(events[i].method, i == bad ? nasty : events[i].parameters);
      }
    });
  }
}

using HearEvent = std::function<void(const std::string&, const Json&)>;

TEST(NastyMessagesTest, TheConsoleStandsThem) {
  TellNastyPages<HearEvent>([] {
    auto console = std::make_shared<PageConsole>([](double) { return false; });
    console->SetMainFrame("F");
    return [console](const std::string& method, const Json& parameters) {
      console->Hear({method, parameters, false, 1000});
      for (const ConsoleMessage& message : console->Read({}).messages) {
        EXPECT_GE(message.line, 0);
        EXPECT_GE(message.column, 0);
      }
    };
  });
}

TEST(NastyMessagesTest, TheNetworkStandsThem) {
  TellNastyPages<HearEvent>([] {
    auto log = std::make_shared<NetworkLog>(NetworkLog::Surroundings{
        [](double from, double) { return from <= 0; }, [] { return 1e6; }});
    return [log](const std::string& method, const Json& parameters) {
      log->Hear({method, parameters, false, 1000});
      log->List({});
    };
  });
}

TEST(NastyMessagesTest, DialogsAndLoadsStandThem) {
  TellNastyPages<HearEvent>([] {
    return [dialogs = DialogReader(), loads = PageLoads()](
               const std::string& method, const Json& parameters) mutable {
      dialogs.Hear(method, parameters);
      loads.Hear(method, parameters);
    };
  });
}

TEST(NastyMessagesTest, WhatListensStandsThem) {
  TellNastyPages<HearEvent>([] {
    auto tools = std::make_shared<FakeTools>();
    auto listening =
        std::make_shared<PageListening>(PageListening::Surroundings{
            [](const std::string&) {}, [](const ToolsEvent&) {},
            [](uint64_t) {}, [](double time) { return time > 1e200; }});
    listening->Start(tools->channel, [] {});
    return
        [tools, listening](const std::string& method, const Json& parameters) {
          listening->OnEvent({method, parameters, false, 1000});
          if (method == "Network.webSocketHandshakeResponseReceived") {
            for (int i = 0; i < 20 && !tools->IsIdle(); ++i) {
              tools->Answer(Json::object());
            }
          }
        };
  });
}

// Runs |start|, which asks the tools, once for each nasty variant of each of
// the |answers|.
void AnswerNastily(
    const std::vector<Json>& answers,
    const std::function<std::shared_ptr<void>(FakeTools&)>& start) {
  for (size_t bad = 0; bad < answers.size(); ++bad) {
    SCOPED_TRACE(bad);
    ForEachNasty(answers[bad], [&](const Json& nasty) {
      FakeTools tools;
      const std::shared_ptr<void> alive = start(tools);
      for (size_t i = 0; i < answers.size() && !tools.IsIdle(); ++i) {
        tools.Answer(i == bad ? nasty : answers[i]);
      }
      // A script that takes too long has another moment to say so.
      tools.Pass(std::chrono::minutes(1));
      tools.Pass(std::chrono::minutes(1));
      tools.channel->End();  // Whoever still waits hears so.
      tools.queue->RunDue();
    });
  }
}

// Has to be true before nobody has it any more.
std::shared_ptr<bool> HasToBeTold() {
  return {new bool(false), [](const bool* was_told) {
            EXPECT_TRUE(*was_told);
            delete was_told;
          }};
}

// What starts a script. It has to end, whatever the tools answer.
std::shared_ptr<void> StartScript(FakeTools& tools,
                                  std::optional<ElementPath> element) {
  const std::shared_ptr<bool> told = HasToBeTold();
  ScriptOrder order;
  order.script = "go()\n";
  order.element = std::move(element);
  RunScript(tools.queue, tools.channel, order, [told](const ScriptResult& ran) {
    *told = true;
    EXPECT_GE(ran.line, 0);
    EXPECT_GE(ran.column, 0);
    if (ran.value) {
      ToText(*ran.value);
    }
  });
  return nullptr;
}

TEST(NastyMessagesTest, ScriptsStandThem) {
  const std::vector<Json> endings = {
      {{"result", {{"value", {{"json", "[1, 2]"}, {"length", 6}}}}}},
      {{"result", {{"value", {{"thrown", "Error: x\n    at page.run:36:2"}}}}}},
      {{"result", {{"value", {{"problem", "it is a circle"}}}}}},
      {{"exceptionDetails",
        {{"text", "Uncaught"},
         {"lineNumber", 40},
         {"columnNumber", 2},
         {"exception",
          {{"value", 5}, {"description", "Error: x\n    at page.run:36:2"}}}}}},
      {{"exceptionDetails", {{"lineNumber", 40}, {"columnNumber", 2}}}}};
  const ElementPath path{{{1, 2}}};
  for (const Json& ending : endings) {
    AnswerNastily({Json::object(), ending}, [](FakeTools& tools) {
      return StartScript(tools, std::nullopt);
    });
    AnswerNastily({ending, ending}, [](FakeTools& tools) {
      return StartScript(tools, std::nullopt);
    });
    AnswerNastily(
        {{{"result", {{"objectId", "D"}}}},
         {{"node", {{"backendNodeId", 1}}}},
         {{"object", {{"objectId", "E"}}}},
         Json::object(),
         {{"result", {{"value", true}}}},
         ending},
        [&path](FakeTools& tools) { return StartScript(tools, path); });
  }
}

TEST(NastyMessagesTest, WaitingForInputStandsThem) {
  AnswerNastily({{{"frameTree", {{"frame", {{"id", "F"}}}}}},
                 {{"executionContextId", 5}},
                 {{"result", {{"value", {0, 0, 0, 0, 0, 0}}}}},
                 {{"result", {{"value", {1, 0, 0, 0, 0, 0}}}}}},
                [](FakeTools& tools) {
                  auto arrivals =
                      std::make_shared<InputArrivals>(tools.channel);
                  arrivals->Watch(1, [weak = std::weak_ptr(arrivals)] {
                    if (const auto alive = weak.lock()) {
                      KeyInput key;
                      key.kind = KeyInput::Kind::kDown;
                      alive->Sent(1, 1, key);
                      alive->Receipt(1, true);
                      alive->WhenThere([] {});
                    }
                  });
                  return arrivals;
                });
}

TEST(NastyMessagesTest, LookingAtAnElementStandsThem) {
  const Json styles = Json::parse(R"json({
      "attributesStyle": {"cssProperties": [{"name": "width", "value": "1"}]},
      "inlineStyle": {"cssProperties": [
        {"name": "top", "value": "1", "text": "x", "important": true}]},
      "inherited": [{"matchedCSSRules": []}],
      "matchedCSSRules": [{"rule": {"origin": "regular", "styleSheetId": "S",
        "layers": [{"text": "a"}], "selectorList": {"text": "p"},
        "style": {"cssProperties": [
          {"name": "margin", "value": "var(--m)", "text": "x",
           "range": {"startLine": 1}},
          {"name": "border", "value": "1", "text": "x",
           "longhandProperties": [{"name": "border-left"}]},
          {"name": "margin-left", "value": ""}]}}}]})json");
  const Json box = {{"model",
                     {{"margin", {0, 0, 9, 0, 9, 9, 0, 9}},
                      {"border", {0, 0, 9, 0, 9, 9, 0, 9}},
                      {"padding", {0, 0, 9, 0, 9, 9, 0, 9}},
                      {"content", {0, 0, 9, 0, 9, 9, 0, 9}}}}};
  const Json html = {{"html", "<p>"}, {"length", 3}};
  AnswerNastily(
      {{{"result", {{"objectId", "D"}}}},
       {{"node", {{"backendNodeId", 1}}}},
       {{"object", {{"objectId", "E"}}}},
       {{"result", {{"value", html}}}},
       box,
       Json::object(),
       Json::object(),
       Json::object(),
       {{"nodeId", 3}},
       styles,
       {{"computedStyle", {{{"name", "top"}, {"value", "1px"}}}}}},
      [](FakeTools& tools) {
        auto reader = std::make_shared<ElementReader>(tools.channel);
        reader->OnEvent("CSS.styleSheetAdded", {{"header",
                                                 {{"styleSheetId", "S"},
                                                  {"sourceURL", "http://a/"},
                                                  {"startLine", 2147483647}}}});
        DetailsQuery query;
        query.path = {{{1, 2}}};
        reader->Read(query, [told = HasToBeTold()](const ElementDetails&) {
          *told = true;
        });
        return reader;
      });
}

TEST(NastyMessagesTest, MeasuringStandsThem) {
  const Json page = Json::parse(R"json({"firstByte": 5, "ready": 6,
      "largest": {"at": 1, "element": "p", "url": ""},
      "shifts": [{"at": 1, "score": 0.1, "elements": ["p"]}], "blocked": 1,
      "scripts": [{"url": "", "name": "f", "ms": 1}], "elements": 3})json");
  AnswerNastily({{{"frameTree", {{"frame", {{"id", "F"}}}}}},
                 {{"executionContextId", 5}},
                 {{"result", {{"value", page}}}},
                 Json::object(),
                 {{"metrics", {{{"name", "JSHeapUsedSize"}, {"value", 1}}}}}},
                [](FakeTools& tools) -> std::shared_ptr<void> {
                  MeasurePage(tools.channel,
                              [told = HasToBeTold()](ToolsAnswer::State,
                                                     const PageMeasures&) {
                                *told = true;
                              });
                  return nullptr;
                });
}

TEST(NastyMessagesTest, LoggingInStandsThem) {
  const LoginChallenge challenge{"http://a", "Shop"};
  const Json asked = {{"requestId", "R"},
                      {"resourceType", "Document"},
                      {"frameId", "F"},
                      {"authChallenge",
                       {{"origin", challenge.origin},
                        {"realm", challenge.realm},
                        {"source", "Server"}}}};
  const Json frame = {{"frameTree", {{"frame", {{"id", "F"}}}}}};
  for (const char* method : {"Fetch.authRequired", "Fetch.requestPaused"}) {
    ForEachNasty(asked, [&](const Json& nasty) {
      FakeTools tools;
      const auto attempt = std::make_shared<LoginAttempt>(
          tools.channel,
          LoginAttempt::Answer{challenge, Credentials{"ann", "x"}});
      attempt->Start([](bool) {});
      tools.Answer(frame);
      tools.Answer(Json::object());
      attempt->OnEvent(method, nasty);
      attempt->OnEvent(method, asked);
      attempt->Finish();
      while (!tools.IsIdle()) {
        tools.Answer(Json::object());
      }
    });
  }
  ForEachNasty(frame, [&](const Json& nasty) {
    FakeTools tools;
    const auto attempt =
        std::make_shared<LoginAttempt>(tools.channel, std::nullopt);
    attempt->Start([](bool) {});
    tools.Answer(nasty);
    tools.Answer(Json::object());
    attempt->OnEvent("Fetch.authRequired", asked);
  });
}

TEST(NastyMessagesTest, WhatAClickHasHitStandsThem) {
  const Json hit = {{"meant", true}, {"name", "<button>"}};
  const Json hits = {
      {"down", hit}, {"up", hit}, {"clicks", Json::array({hit, hit})}};
  AnswerNastily({{{"result", {{"value", hits}}}}}, [](FakeTools& tools) {
    auto arrivals = std::make_shared<InputArrivals>(tools.channel);
    arrivals->AskForHits(7, [](const std::optional<ClickHits>&) {});
    return arrivals;
  });
}

// The page has thrown these itself, as something with a "stack".
TEST(NastyMessagesTest, AStackMayNameAnyPlace) {
  for (const std::string place :
       {"999999999999999999999:1", "36:999999999999999999999",
        "2147483647:2147483647", "2147483648:1", "0:0", "-5:-5", ":",
        "36:", "36", "a:b", "0000000000000000000000036:1"}) {
    FakeTools tools;
    std::optional<ScriptResult> told;
    ScriptOrder order;
    order.script = "go()";
    RunScript(tools.queue, tools.channel, order,
              [&told](const ScriptResult& ran) { told = ran; });
    tools.Answer(Json::object());
    tools.Answer({{"result",
                   {{"value",
                     {{"thrown", "Error: x\n    at page.run:" + place +
                                     "\n    at f (http://a/:1:2)"}}}}}});
    ASSERT_TRUE(told) << place;
    EXPECT_EQ(told->outcome, ScriptResult::Outcome::kThrew) << place;
    EXPECT_EQ(told->error, "Error: x") << place;
    EXPECT_NE(told->stack.find("at f (http://a/:1:2)"), std::string::npos);
    EXPECT_LE(told->line, 1) << place;
  }
}

// Whoever writes or copies it needs a little of the stack for each level.
TEST(NastyMessagesTest, AResultMayBeNestedAnyDepth) {
  FakeTools tools;
  std::optional<ScriptResult> told;
  ScriptOrder order;
  order.script = "go()";
  order.most_characters = 2'000'000;
  RunScript(tools.queue, tools.channel, order,
            [&told](const ScriptResult& ran) { told = ran; });
  tools.Answer(Json::object());
  const std::string deep =
      std::string(1'000'000, '[') + std::string(1'000'000, ']');
  tools.Answer(
      {{"result", {{"value", {{"json", deep}, {"length", deep.size()}}}}}});
  ASSERT_TRUE(told);
  EXPECT_EQ(told->outcome, ScriptResult::Outcome::kNotJson);
  EXPECT_FALSE(told->value);
}

// If one of us has a mistake after all, only these tools end.
TEST(NastyMessagesTest, ASurpriseEndsOnlyTheChannel) {
  FakeTools tools;
  FakeTools others;
  bool has_ended = false;
  std::optional<ToolsAnswer> answer;
  ToolsListener listener;
  listener.event = [](const std::string&, const Json&) {
    throw std::runtime_error("a mistake");
  };
  listener.ended = [&has_ended] { has_ended = true; };
  tools.channel->Listen(listener);
  tools.channel->Call("Some.thing", Json::object(),
                      [&answer](const ToolsAnswer& told) { answer = told; });
  EXPECT_NO_THROW({
    tools.channel->inbox()->OnToolsMessage(R"({"method": "Some.event"})");
    tools.queue->RunDue();
  });
  EXPECT_TRUE(tools.channel->has_ended());
  EXPECT_TRUE(has_ended);
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer->state, ToolsAnswer::State::kEnded);

  others.channel->Call("Some.thing", Json::object(), [](const ToolsAnswer&) {
    throw std::runtime_error("a mistake");
  });
  EXPECT_NO_THROW(others.Answer(Json::object()));
  EXPECT_TRUE(others.channel->has_ended());
}

}  // namespace
}  // namespace t1000
