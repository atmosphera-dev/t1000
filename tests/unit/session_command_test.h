// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_UNIT_SESSION_COMMAND_TEST_H_
#define T1000_TESTS_UNIT_SESSION_COMMAND_TEST_H_

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "command_recorder.h"
#include "commands/session_guard.h"
#include "commands/session_services.h"
#include "fake_clock.h"
#include "fake_engine.h"
#include "page_builder.h"
#include "serve/core_commands.h"

namespace t1000 {

// What the commands work with, made before the registry that needs it.
struct SessionWorld {
  FakeClock clock;
  std::shared_ptr<TaskQueue> queue =
      std::make_shared<TaskQueue>(clock.AsClock());
  std::shared_ptr<FakeEngine> engine = std::make_shared<FakeEngine>();
  SessionServices services =
      MakeSessionServices(queue,
                          std::make_shared<SessionManager>(queue, engine));
};

inline const Caller kAgent{"claude", CallerKind::kAgent};
inline const Caller kPerson{"Ann", CallerKind::kPerson};

// All commands of the core, on a real session manager with an engine the test
// plays, and with the guard. Agents call through the plugin "mcp".
class SessionCommandTest : private SessionWorld, public CommandTest {
 protected:
  SessionCommandTest()
      : CommandTest(queue, std::make_shared<SessionGuard>(services)) {
    RegisterCoreCommands(registry_, services, events_);
    Run();
  }

  using SessionWorld::engine;
  using SessionWorld::services;

  void Pass(TaskQueue::Duration duration) {
    clock.Advance(duration);
    Run();
  }

  EngineSessionEvents& Engine(size_t session = 0) {
    return *engine->sessions.at(session)->events();
  }

  CallAnswer CallAs(const Caller& caller,
                    const std::string& command,
                    const Json& parameters = Json::object()) {
    CallAnswer answer;
    last_call_ =
        registry_->Call("mcp", caller, command, parameters, answer.Function());
    Run();
    return answer;
  }
  CallAnswer Ask(const std::string& command,
                 const Json& parameters = Json::object()) {
    return CallAs(kAgent, command, parameters);
  }

  // Opens the session |session_| with the tab |tab_|.
  void OpenTab(const Json& options = Json::object()) {
    const CallAnswer opened = Ask("session.open", options);
    const size_t number = engine->sessions.size() - 1;
    Engine(number).OnPrepared({}, {});
    Engine(number).OnStateChanged("ACTIVE");
    Run();
    session_ = opened.value()["session"];
    const CallAnswer tab = Ask("tab.open", {{"session", session_}});
    Engine(number).OnViewReady(engine->sessions[number]->views.back());
    Run();
    tab_ = tab.value()["tab"];
  }

  // The engine has loaded document 1 with these elements.
  void Load(const std::string& title,
            std::vector<Element> elements = {},
            int status = 200) {
    ++document_;
    Engine().OnTitleChanged(1, document_, title);
    Engine().OnNavigationComplete(1, ++request_, document_, status);
    Show(std::move(elements));
  }
  void Show(std::vector<Element> elements) {
    PageUpdate update = WholePage(
        ++sequence_,
        {MakeFrame("main", Make(1, "rootWebArea", "", std::move(elements)))});
    update.document = document_;
    Engine().OnPageUpdate(1, update);
    Run();
  }

  // Goes to a page as an agent, which has then been told of it.
  void GoTo(const std::string& title, std::vector<Element> elements = {}) {
    const CallAnswer answer =
        Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/"}});
    Load(title, std::move(elements));
    EXPECT_EQ(answer.code(), "");
  }

  void Blindfold(bool on, const Caller& caller = kAgent) {
    EXPECT_EQ(CallAs(caller, on ? "blindfold.on" : "blindfold.off",
                     {{"session", session_}})
                  .code(),
              "");
  }

  // Something that a blindfold hides.
  void Happen(const std::string& kind) {
    services.sharing->Note(session_, services.sharing->Period(session_),
                           {kind, tab_, {}});
    Run();
  }

  // The names of the events that came with an answer.
  static std::vector<std::string> EventsWith(const CallAnswer& answer) {
    const Json events = answer.code().empty()
                            ? answer.value().value("events", Json::array())
                            : answer.error().events;
    std::vector<std::string> names;
    for (const Json& event : events.is_null() ? Json::array() : events) {
      names.push_back(event.value("event", "earlier"));
    }
    return names;
  }

  std::string session_;
  std::string tab_;
  uint64_t last_call_ = 0;
  uint64_t document_ = 0;
  uint64_t request_ = 0;
  uint64_t sequence_ = 0;
};

}  // namespace t1000

#endif  // T1000_TESTS_UNIT_SESSION_COMMAND_TEST_H_
