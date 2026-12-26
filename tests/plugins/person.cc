// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Lets a test that can only be an agent play a person as well: "person.call"
// calls any command for the person Ann, and "person.heard" returns all events
// that plugins have heard so far.
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include "t1000/plugin.hpp"

namespace {

using Json = nlohmann::json;
using t1000::plugin::Host;
using t1000::plugin::Outcome;
using t1000::plugin::Require;

class PersonPlugin final : public t1000::plugin::Plugin {
 public:
  PersonPlugin(Host host, std::string_view) : host_(host) {}

  void Start() override {
    Require(host_.Subscribe(""), "subscribe");
    Require(
        host_.RegisterCommand("person.call", "Calls a command for a person.",
                              R"({"type": "object", "properties": {
                      "command": {"type": "string"},
                      "parameters": {"type": "string"}},
                    "required": ["command", "parameters"],
                    "additionalProperties": false})"),
        "register_command");
    Require(host_.RegisterCommand("person.heard", "Returns the events.",
                                  R"({"type": "object", "properties": {},
                                      "additionalProperties": false})"),
            "register_command");
  }

  void OnEvent(std::string_view name, std::string_view json) override {
    Json data = Json::parse(json);
    // An answer with all events must not become one of them.
    if (name == "call.started" && data["command"] == "person.heard") {
      own_calls_.insert(data["call"].get<uint64_t>());
      return;
    }
    if (name == "call.finished" &&
        own_calls_.erase(data["call"].get<uint64_t>()) > 0) {
      return;
    }
    heard_.push_back({{"name", name}, {"data", std::move(data)}});
  }

  void OnCommand(uint64_t call,
                 std::string_view command,
                 std::string_view parameters,
                 const t1000_caller&) override {
    if (command == "person.heard") {
      host_.Reply(call, Json{{"heard", heard_}}.dump());
      return;
    }
    const Json given = Json::parse(parameters);
    const t1000_caller ann = {T1000_STRING("Ann"), T1000_PERSON, 0};
    Require(host_.Call(
                given["command"].get<std::string>(),
                given["parameters"].get<std::string>(),
                [host = host_, call](const Outcome& outcome) {
                  host.Reply(call, outcome);
                },
                &ann),
            "call");
  }

 private:
  const Host host_;
  Json heard_ = Json::array();
  std::set<uint64_t> own_calls_;  // Of "person.heard".
};

}  // namespace

T1000_EXPORT_PLUGIN(PersonPlugin, "person", "1.0")
