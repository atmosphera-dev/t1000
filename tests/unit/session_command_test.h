// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_UNIT_SESSION_COMMAND_TEST_H_
#define T1000_TESTS_UNIT_SESSION_COMMAND_TEST_H_

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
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
#include "feed/picture.h"
#include "page_builder.h"
#include "serve/core_commands.h"

namespace t1000 {

// What the commands work with, made before the registry that needs it.
struct SessionWorld {
  explicit SessionWorld(std::vector<CertificateRule> rules)
      : certificates(std::move(rules)) {}

  const std::vector<CertificateRule> certificates;
  FakeClock clock;
  std::shared_ptr<TaskQueue> queue =
      std::make_shared<TaskQueue>(clock.AsClock());
  std::shared_ptr<FakeEngine> engine = std::make_shared<FakeEngine>();
  // What the manager takes for the time of day. A test may put its own here.
  std::shared_ptr<std::function<double()>> system_time_ms =
      std::make_shared<std::function<double()>>(
          SessionManagerOptions().system_time_ms);
  // There is no other thread, so what takes long is done on this one, too.
  SessionServices services = MakeSessionServices(
      queue,
      queue,
      std::make_shared<SessionManager>(queue, engine, Options()));

 private:
  SessionManagerOptions Options() const {
    SessionManagerOptions options;
    options.certificates = certificates;
    options.system_time_ms = [time = system_time_ms] { return (*time)(); };
    return options;
  }
};

inline const Caller kAgent{"claude", CallerKind::kAgent};
inline const Caller kPerson{"Ann", CallerKind::kPerson};

// All commands of the core, on a real session manager with an engine the test
// plays, and with the guard. Agents call through the plugin "mcp".
class SessionCommandTest : private SessionWorld, public CommandTest {
 protected:
  explicit SessionCommandTest(
      std::vector<CertificateRule> rules = DefaultCertificateRules())
      : SessionWorld(std::move(rules)),
        CommandTest(queue, std::make_shared<SessionGuard>(services)) {
    RegisterCoreCommands(registry_, services, events_);
    events_->AddObserverForPeopleToo([this](const Event& event) {
      if (MayHear(CallerKind::kPerson, event)) {
        people_heard_.push_back(event);
      }
    });
    Run();
  }

  // As the service ends: what still waits must not keep everything alive.
  ~SessionCommandTest() override {
    services.manager->Shutdown([] {});
    Run();
    for (const auto& session : engine->sessions) {
      if (const auto events = session->events()) {
        events->OnClosed("closed");
      }
    }
    queue->Stop();
    queue->Run();
  }

  using SessionWorld::engine;
  using SessionWorld::services;
  using SessionWorld::system_time_ms;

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
    // The one that WholePage() gives to pages.
    Engine(number).OnViewGeometry(1, 1);
    Run();
    tab_ = tab.value()["tab"];
  }

  // The engine has loaded document 1 with these elements.
  void Load(const std::string& title,
            std::vector<Element> elements = {},
            int status = 200) {
    ++document_;
    title_ = title;
    Engine().OnTitleChanged(1, document_, title);
    Engine().OnNavigationComplete(1, ++request_, document_, status);
    Show(std::move(elements));
  }
  // The engine described it |ago|. It arrives now.
  void Show(std::vector<Element> elements,
            TaskQueue::Duration ago = TaskQueue::Duration::zero()) {
    elements_ = elements;
    Element root = Make(1, "rootWebArea", title_, std::move(elements));
    root.node.bounds = PageRect{0, 0, 1280, 800};
    PageUpdate update = WholePage(++sequence_, {MakeFrame("main", root)});
    update.document = document_;
    update.geometry = geometry_;
    update.clock = session_clock_;
    update.capture_time_us =
        Now() -
        std::chrono::duration_cast<std::chrono::microseconds>(ago).count();
    Engine().OnPageUpdate(1, update);
    Run();
  }

  // What the engine tells after a blindfold about a page that stands still.
  void DescribeAgain() {
    Pass(std::chrono::milliseconds(1));
    Engine().OnViewGeometry(1, ++geometry_);
    Show(elements_);
    Draw(1280, 800);
    CatchUp();
  }

  // The engine has nothing more to tell.
  void CatchUp() {
    auto& open = engine->sessions.at(0)->catch_ups;
    while (!open.empty()) {
      for (const auto& [view, number] : std::exchange(open, {})) {
        Engine().OnCaughtUp(view, number);
      }
      Run();
    }
  }

  // On the clock of the session, which is that of the test.
  uint64_t Now() const {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            services.core->Now().time_since_epoch())
            .count());
  }

  // Goes to a page as an agent, which has then been told of it.
  void GoTo(const std::string& title, std::vector<Element> elements = {}) {
    const CallAnswer answer =
        Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/"}});
    Load(title, std::move(elements));
    EXPECT_EQ(answer.code(), "");
  }

  // The tab shows a gray picture of its page, of this many pixels, that the
  // engine began to draw |ago|.
  void Draw(int width,
            int height,
            double scale = 1,
            size_t stream = 0,
            TaskQueue::Duration ago = {}) {
    PictureInfo info;
    info.document = document_;
    info.sequence = ++pictures_;
    info.width = width;
    info.height = height;
    info.stride = static_cast<size_t>(width) * 4;
    info.scale = scale;
    info.capture_time_us = Now();
    info.begin_time_us =
        info.capture_time_us -
        std::chrono::duration_cast<std::chrono::microseconds>(ago).count();
    info.clock = session_clock_;
    engine->sessions.at(0)->streams.at(stream)->OnPicture(
        info, [](uint8_t* pixels, size_t size) {
          std::fill_n(pixels, size, uint8_t{0x80});
          return true;
        });
    Run();
  }

  // The engine accepts all input until no more comes.
  // Lets the hand rest where it does.
  void AcceptInput(EngineViewId view = 1) {
    auto& inputs = engine->sessions.at(0)->inputs;
    while (accepted_ < inputs.size()) {
      const Input input = inputs[accepted_].input;
      Engine().OnInputDone(view, ++accepted_, "accepted");
      Run();
      if (accepted_ == inputs.size() &&
          std::holds_alternative<PointerInput>(input)) {
        Pass(std::chrono::milliseconds(90));  // The longest rest.
      }
    }
  }

  // A person clicks and types only while they have control.
  void TakeControl(const Caller& person = kPerson) {
    EXPECT_EQ(CallAs(person, "control.take", {{"session", session_}}).code(),
              "");
  }
  void GiveControl(const Caller& person = kPerson) {
    EXPECT_EQ(CallAs(person, "control.give", {{"session", session_}}).code(),
              "");
  }

  // As CallAs(), but a person takes control for it and gives it back, unless
  // they have it.
  CallAnswer ActAs(const Caller& caller,
                   const std::string& command,
                   const Json& parameters = Json::object()) {
    if (caller.kind == CallerKind::kAgent || HasControl(caller)) {
      return CallAs(caller, command, parameters);
    }
    TakeControl(caller);
    const CallAnswer answer = CallAs(caller, command, parameters);
    GiveControl(caller);
    return answer;
  }
  bool HasControl(const Caller& person) const {
    return !services.sharing->Check(person, session_, SessionUse::kAct);
  }

  // A person takes control for it, and gives it back with the blindfold, unless
  // they had it before.
  void Blindfold(bool on, const Caller& caller = kAgent) {
    const bool is_person = caller.kind == CallerKind::kPerson;
    if (is_person && on && !HasControl(caller)) {
      TakeControl(caller);
      gives_control_ = true;
    }
    EXPECT_EQ(CallAs(caller, on ? "blindfold.on" : "blindfold.off",
                     {{"session", session_}})
                  .code(),
              "");
    if (is_person && !on && std::exchange(gives_control_, false)) {
      GiveControl(caller);
    }
    if (!on && document_ > 0 && describes_again_) {
      DescribeAgain();
    }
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

  // How often the engine was asked for something.
  long Asked(const std::string& call) const {
    const auto& calls = engine->sessions.at(0)->calls;
    return std::count(calls.begin(), calls.end(), call);
  }

  static std::shared_ptr<SessionClock> SameClock() {
    auto same = std::make_shared<SessionClock>();
    same->Set(0, 0);
    return same;
  }

  std::shared_ptr<SessionClock> session_clock_ = SameClock();
  std::vector<Event> people_heard_;
  std::string title_;              // Of the page.
  std::vector<Element> elements_;  // The same.
  uint64_t geometry_ = 1;
  bool describes_again_ = true;  // After a blindfold, by itself.
  bool gives_control_ = false;   // With the blindfold, see Blindfold().
  std::string session_;
  std::string tab_;
  uint64_t last_call_ = 0;
  uint64_t document_ = 0;
  uint64_t request_ = 0;
  uint64_t sequence_ = 0;
  uint64_t pictures_ = 0;
  size_t accepted_ = 0;
};

}  // namespace t1000

#endif  // T1000_TESTS_UNIT_SESSION_COMMAND_TEST_H_
