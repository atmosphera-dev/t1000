// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The plugin of visit.c in C++, as an example and for the tests. Its command is
// "visit-cpp.run". If its configuration also has a "through", it calls that
// command for its visit, instead of using a session of its own.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include "t1000/plugin.hpp"

namespace {

using Json = nlohmann::json;
using t1000::plugin::Completion;
using t1000::plugin::Host;
using t1000::plugin::Outcome;
using t1000::plugin::Require;

// Calls |command|. If it cannot be called or fails, that is what |done| gets;
// otherwise |next| gets the result.
void CallNext(Host host,
              const std::string& command,
              const Json& parameters,
              Completion done,
              std::function<void(const Json& result)> next) {
  const t1000_status status =
      host.Call(command, parameters.dump(),
                [done, next = std::move(next)](const Outcome& outcome) {
                  if (outcome.ok) {
                    next(Json::parse(outcome.json));
                  } else {
                    done(outcome);
                  }
                });
  if (status != T1000_OK) {
    done({false, t1000::plugin::ErrorJson("shutting-down",
                                          "T1000 is shutting down.")});
  }
}

// Goes to |url| in a new session, closes it, and gives |done| what tab.goto
// did.
void Visit(Host host, const std::string& url, Completion done) {
  CallNext(
      host, "session.open", {{"name", "visit-cpp"}}, done,
      [=](const Json& opened) {
        const std::string session = opened["session"];
        // Once there is a session, every way out closes it first.
        const Completion finish = [=](const Outcome& outcome) {
          const std::string json(outcome.json);
          const bool ok = outcome.ok;
          const Completion closed = [=](const Outcome&) { done({ok, json}); };
          CallNext(host, "session.close", {{"session", session}}, closed,
                   [=](const Json&) { closed({true, ""}); });
        };
        CallNext(host, "tab.open", {{"session", session}}, finish,
                 [=](const Json& tab) {
                   CallNext(
                       host, "tab.goto", {{"tab", tab["tab"]}, {"url", url}},
                       finish,
                       [=](const Json& page) { finish({true, page.dump()}); });
                 });
      });
}

class VisitPlugin final : public t1000::plugin::Plugin {
 public:
  VisitPlugin(Host host, std::string_view config)
      : host_(host), config_(Json::parse(config)) {}

  void Start() override {
    Require(host_.Subscribe("session."), "subscribe");
    Require(host_.Subscribe("tab."), "subscribe");
    const Json schema = {{"type", "object"},
                         {"properties", {{"url", {{"type", "string"}}}}},
                         {"required", {"url"}},
                         {"additionalProperties", false}};
    Require(host_.RegisterCommand("visit-cpp.run",
                                  "Goes to a URL in a session of its own.",
                                  schema.dump()),
            "register_command");
    if (!config_.contains("url")) {
      return;
    }
    const Completion report = [host = host_](const Outcome& outcome) {
      host.LogInfo(
          "visited: " + std::string(outcome.ok ? "result " : "error ") +
          std::string(outcome.json));
    };
    const std::string url = config_["url"];
    if (config_.contains("through")) {
      CallNext(host_, config_["through"], {{"url", url}}, report,
               [report](const Json& result) { report({true, result.dump()}); });
    } else {
      Visit(host_, url, report);
    }
  }

  void Stop() override { host_.LogInfo("stopped"); }

  void OnEvent(std::string_view name, std::string_view json) override {
    host_.LogInfo("event: " + std::string(name) + " " + std::string(json));
  }

  void OnCommand(uint64_t call,
                 std::string_view,
                 std::string_view parameters,
                 const t1000_caller&) override {
    Visit(host_, Json::parse(parameters)["url"],
          [host = host_, call](const Outcome& outcome) {
            host.Reply(call, outcome);
          });
  }

 private:
  const Host host_;
  const Json config_;
};

}  // namespace

T1000_EXPORT_PLUGIN(VisitPlugin, "visit-cpp", "1.0")
