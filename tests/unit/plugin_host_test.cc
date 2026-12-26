// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Plugins with real delivery threads and a real core thread. The commands they
// call are the test's.
#include "plugins/host.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "journal.h"
#include "scripted_plugin.h"

namespace t1000 {
namespace {

using Lines = std::vector<std::string>;

Json EmptySchema() {
  return {{"type", "object"},
          {"properties", Json::object()},
          {"additionalProperties", false}};
}

// The code of an answer from ScriptedPlugin::Call(), or a result as it is.
std::string CodeOf(const std::string& answer) {
  const std::string error = "error ";
  if (!answer.starts_with(error)) {
    return answer;
  }
  return (*ParseJson(answer.substr(error.size())))["code"];
}

int64_t MachineTime() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::string WithoutTime(const std::string& event) {
  Json json = Json::parse(event);
  EXPECT_TRUE(json["time_us"].is_number_integer()) << event;
  json.erase("time_us");
  return ToText(json);
}

class PluginHostTest : public testing::Test {
 protected:
  PluginHostTest() {
    ScriptedEntry<1>::plugin = &one_;
    ScriptedEntry<2>::plugin = &two_;
    ScriptedEntry<3>::plugin = &three_;
    // "core.echo" answers at once, "core.never" not at all.
    AddCommand("core.echo", [](const CommandCall& call, CommandDone reply) {
      CommandResult result;
      result.value = {{"plugin", call.plugin}, {"caller", call.caller.label}};
      reply(result);
    });
    AddCommand("core.never", [](const CommandCall&, CommandDone) {});
  }

  ~PluginHostTest() override {
    host_.Stop();
    core_.Stop();
  }

  void AddCommand(const std::string& name, CommandHandler handler) {
    EXPECT_FALSE(registry_->Register({name, "", EmptySchema(), handler}));
  }

  static PluginSource Source(const t1000_entry& entry, Json config = {}) {
    return {"/plugins/" + ToString(entry.id) + ".so", &entry,
            std::move(config)};
  }

  std::string Start(const std::vector<PluginSource>& sources) {
    return host_.Start(sources).value_or("");
  }
  void StartOne() { ASSERT_EQ(Start({one}), ""); }
  void StartTwo() { ASSERT_EQ(Start({one, two}), ""); }

  // Returns when the core has done everything posted before.
  void WaitForCore() {
    std::promise<void> done;
    core_.queue()->Post([&done] { done.set_value(); });
    done.get_future().wait();
  }

  void Emit(const std::string& name) {
    core_.queue()->Post(
        [this, name] { events_->Emit({name, Json::object()}); });
  }

  // Calls a command from outside of any plugin, and writes the answer.
  void CallFromOutside(const std::string& command) {
    registry_->Call("outside", Caller{"Ann", CallerKind::kPerson}, command,
                    Json::object(),
                    [this, command](const CommandResult& result) {
                      journal_.Add(command + " " +
                                   (result.error ? result.error->code
                                                 : ToText(result.value)));
                    });
  }

  Journal journal_;
  Journal log_;
  ScriptedPlugin one_;
  ScriptedPlugin two_;
  ScriptedPlugin three_;
  const PluginSource one = Source(ScriptedEntry<1>::kEntry, {{"a", 1}});
  const PluginSource two = Source(ScriptedEntry<2>::kEntry, Json::object());
  const PluginSource three = Source(ScriptedEntry<3>::kEntry, Json::object());
  CoreThread core_;
  const std::shared_ptr<EventBus> events_ =
      std::make_shared<EventBus>(core_.queue());
  const std::shared_ptr<CommandRegistry> registry_ =
      std::make_shared<CommandRegistry>(core_.queue(), events_);
  PluginHost host_{core_.queue(), registry_, events_,
                   [this](const std::string& line) { log_.Add(line); }};
};

TEST_F(PluginHostTest, StartsInOrderAndStopsInReverse) {
  for (auto [plugin, name] :
       {std::pair(&one_, "one"), std::pair(&two_, "two")}) {
    plugin->create = [this, plugin = plugin, name = name] {
      journal_.Add("create " + std::string(name) + " " + plugin->config);
      return T1000_OK;
    };
    plugin->start = [this, name = name] {
      journal_.Add("start " + std::string(name));
      return T1000_OK;
    };
    plugin->stop = [this, name = name] {
      journal_.Add("stop " + std::string(name));
    };
  }
  ASSERT_NO_FATAL_FAILURE(StartTwo());
  host_.Stop();
  EXPECT_EQ(journal_.Lines(),
            (Lines{"create one {\"a\":1}", "start one", "create two {}",
                   "start two", "stop two", "stop one"}));
  EXPECT_EQ(log_.Lines(),
            (Lines{"[one] started version 1.0 from /plugins/one.so",
                   "[two] started version 1.0 from /plugins/two.so"}));
}

TEST_F(PluginHostTest, CallsAllFunctionsOnTheDeliveryThread) {
  std::vector<std::thread::id> threads;  // Written on that thread only.
  const auto note = [&threads] {
    threads.push_back(std::this_thread::get_id());
  };
  one_.create = [&] {
    note();
    return T1000_OK;
  };
  one_.start = [&] {
    note();
    one_.Subscribe("test.");
    one_.Register("one.run");
    return one_.Call("core.echo", "{}", [&](const std::string&) {
      note();
      journal_.Add("completion");
    });
  };
  one_.on_event = [&](const std::string&, const std::string&) { note(); };
  one_.on_command = [&](uint64_t call, const std::string&, const std::string&) {
    note();
    one_.Reply(call, "{}");
  };
  one_.stop = note;
  ASSERT_NO_FATAL_FAILURE(StartOne());
  Emit("test.a");
  CallFromOutside("one.run");
  EXPECT_TRUE(journal_.WaitFor("completion"));
  EXPECT_TRUE(journal_.WaitFor("one.run {}"));
  host_.Stop();
  ASSERT_EQ(threads.size(), 6u);
  for (const std::thread::id thread : threads) {
    EXPECT_EQ(thread, threads[0]);
    EXPECT_NE(thread, std::this_thread::get_id());
  }
}

TEST_F(PluginHostTest, OffersOnlySomeFunctionsBeforeStart) {
  one_.create = [&] {
    EXPECT_EQ(one_.api->struct_size, sizeof(t1000_host_api));
    EXPECT_EQ(one_.api->interface_version, 0u);
    EXPECT_EQ(one_.api->get_api(one_.host, Borrow("t1000.none/1")), nullptr);
    EXPECT_EQ(one_.Subscribe(""), T1000_E_NOT_RUNNING);
    EXPECT_EQ(one_.Register("one.run"), T1000_E_NOT_RUNNING);
    EXPECT_EQ(one_.Reply(1, "{}"), T1000_E_NOT_RUNNING);
    EXPECT_EQ(
        one_.Call("core.echo", "{}", [](const std::string&) { ADD_FAILURE(); }),
        T1000_E_NOT_RUNNING);
    one_.Log("hello");
    return T1000_OK;
  };
  ASSERT_NO_FATAL_FAILURE(StartOne());
  EXPECT_EQ(log_.Lines()[0], "[one] hello");
}

TEST_F(PluginHostTest, CompletesCallsWithResultsAndErrors) {
  ASSERT_NO_FATAL_FAILURE(StartOne());
  const auto note = [this](const std::string& answer) { journal_.Add(answer); };
  EXPECT_EQ(one_.Call("core.echo", "{}", note), T1000_OK);
  EXPECT_TRUE(journal_.WaitFor(R"({"caller":"one","plugin":"one"})"));
  const auto note_code = [this](const std::string& answer) {
    journal_.Add(CodeOf(answer));
  };
  EXPECT_EQ(one_.Call("no.such", "{}", note_code), T1000_OK);
  EXPECT_TRUE(journal_.WaitFor("unknown-command"));
  EXPECT_EQ(one_.Call("core.echo", "{\"a\":1}", note_code), T1000_OK);
  EXPECT_TRUE(journal_.WaitFor("bad-parameters"));
}

TEST_F(PluginHostTest, APluginCanGiveUpItsCalls) {
  AddCommand("core.hold", [this](const CommandCall& call, const CommandDone&) {
    call.at_end([this] { journal_.Add("hold ended"); });
  });
  StartTwo();
  uint64_t number = 0;
  EXPECT_EQ(
      one_.Call(
          "core.hold", "{}",
          [this](const std::string& answer) { journal_.Add(CodeOf(answer)); },
          nullptr, &number),
      T1000_OK);
  EXPECT_NE(number, 0u);
  // Not its own.
  EXPECT_EQ(two_.api->cancel(two_.host, number), T1000_OK);
  WaitForCore();
  EXPECT_EQ(journal_.Lines(), Lines{});
  EXPECT_EQ(one_.api->cancel(one_.host, number), T1000_OK);
  EXPECT_TRUE(journal_.WaitFor("hold ended"));
  EXPECT_TRUE(journal_.WaitFor("cancelled"));
  EXPECT_EQ(one_.api->cancel(one_.host, number), T1000_OK);
}

TEST_F(PluginHostTest, SaysForWhomAPluginCalls) {
  one_.start = [&] { return one_.Register("one.run"); };
  one_.on_command = [&](uint64_t call, const std::string&, const std::string&) {
    journal_.Add(one_.last_caller);
    one_.Reply(call, "{}");
  };
  StartOne();
  const auto ignore = [](const std::string&) {};
  const t1000_caller person = {T1000_STRING("Ann"), T1000_PERSON, 0};
  EXPECT_EQ(one_.Call("one.run", "{}", ignore, &person), T1000_OK);
  EXPECT_TRUE(journal_.WaitFor("person Ann"));
  EXPECT_EQ(one_.Call("one.run", "{}", ignore), T1000_OK);
  EXPECT_TRUE(journal_.WaitFor("agent one"));
  const t1000_caller nobody = {{nullptr, 0}, T1000_AGENT, 0};
  EXPECT_EQ(one_.Call("one.run", "{}", ignore, &nobody), T1000_E_INVALID);
}

TEST_F(PluginHostTest, RefusesCallsThatAreNotJsonOrHaveNoCompletion) {
  ASSERT_NO_FATAL_FAILURE(StartOne());
  const auto fail = [](const std::string&) { ADD_FAILURE(); };
  EXPECT_EQ(one_.Call("core.echo", "{", fail), T1000_E_INVALID);
  EXPECT_EQ(one_.Call("core.echo", "", fail), T1000_E_INVALID);
  EXPECT_EQ(one_.api->call(one_.host, Borrow("core.echo"), Borrow("{}"),
                           nullptr, nullptr, nullptr, nullptr),
            T1000_E_INVALID);
  EXPECT_TRUE(
      log_.WaitFor("[one] warning: call() of \"core.echo\" refused: the "
                   "parameters are not JSON"));
}

TEST_F(PluginHostTest, ChecksTheCommandsOfAPlugin) {
  ASSERT_NO_FATAL_FAILURE(StartTwo());
  EXPECT_EQ(one_.Register("one.run"), T1000_OK);
  EXPECT_EQ(one_.Register("one.run"), T1000_E_EXISTS);
  EXPECT_EQ(one_.Register("two.run"), T1000_E_INVALID);
  EXPECT_EQ(one_.Register("one"), T1000_E_INVALID);
  EXPECT_EQ(one_.Register("oneself.run"), T1000_E_INVALID);
  EXPECT_EQ(one_.Register("one.Run"), T1000_E_INVALID);
  EXPECT_EQ(one_.Register("one.other", "{}"), T1000_E_INVALID);
  EXPECT_EQ(one_.Register("one.other", "{"), T1000_E_INVALID);
  const char* const schema =
      R"({"type":"object","properties":{},"additionalProperties":false})";
  EXPECT_EQ(one_.Register("one.other", schema, 3), T1000_E_INVALID);
  EXPECT_EQ(one_.Register("one.other", schema, T1000_FOR_PEOPLE), T1000_OK);
  const auto commands = registry_->List();
  ASSERT_EQ(commands.size(), 4u);
  EXPECT_EQ(commands[2]->name, "one.other");
  EXPECT_EQ(commands[2]->audience, Audience::kPerson);
  EXPECT_EQ(commands[3]->audience, Audience::kAgent);
  EXPECT_EQ(two_.Register("two.run"), T1000_OK);
}

TEST_F(PluginHostTest, NeedsTheFunctionsForWhatAPluginAsksFor) {
  static t1000_plugin_api functions = ScriptedEntry<1>::kFunctions;
  functions.on_event = nullptr;
  functions.on_command = nullptr;
  static t1000_entry entry = ScriptedEntry<1>::kEntry;
  entry.create = [](t1000_host* host, const t1000_host_api* api,
                    t1000_string config, const t1000_plugin_api** out,
                    void** self) {
    const t1000_status status =
        ScriptedEntry<1>::kEntry.create(host, api, config, out, self);
    *out = &functions;
    return status;
  };
  ASSERT_EQ(Start({Source(entry)}), "");
  EXPECT_EQ(one_.Subscribe("tab."), T1000_E_INVALID);
  EXPECT_EQ(one_.Register("one.run"), T1000_E_INVALID);
}

TEST_F(PluginHostTest, OnePluginCallsTheCommandOfAnother) {
  uint64_t number = 0;
  one_.start = [&] {
    return one_.Register("one.add",
                         R"({"type":"object","additionalProperties":false,)"
                         R"("properties":{"n":{"type":"integer"}}})");
  };
  one_.on_command = [&](uint64_t call, const std::string& command,
                        const std::string& parameters) {
    number = call;
    journal_.Add(command + " " + parameters);
    EXPECT_EQ(one_.Reply(call, "{\"n\":8}"), T1000_OK);
  };
  two_.start = [&] { return two_.Subscribe("call."); };
  two_.on_event = [&](const std::string& name, const std::string& json) {
    journal_.Add(name + " " + (*ParseJson(json))["call"].dump());
  };
  ASSERT_NO_FATAL_FAILURE(StartTwo());
  EXPECT_EQ(two_.Call("one.add", "{\"n\":7}",
                      [&](const std::string& answer) { journal_.Add(answer); }),
            T1000_OK);
  EXPECT_TRUE(journal_.WaitFor("one.add {\"n\":7}"));
  EXPECT_TRUE(journal_.WaitFor("{\"n\":8}"));
  // The number the plugin got is the one in the events.
  EXPECT_TRUE(journal_.WaitFor("call.started " + std::to_string(number)));
  EXPECT_TRUE(journal_.WaitFor("call.finished " + std::to_string(number)));
}

TEST_F(PluginHostTest, TakesOneAnswerFromAnyThread) {
  std::promise<uint64_t> called;
  one_.start = [&] { return one_.Register("one.run"); };
  one_.on_command = [&](uint64_t call, const std::string&, const std::string&) {
    called.set_value(call);
  };
  ASSERT_NO_FATAL_FAILURE(StartOne());
  CallFromOutside("one.run");
  const uint64_t call = called.get_future().get();
  EXPECT_EQ(one_.Reply(call + 1, "{}"), T1000_E_NO_CALL);
  // These leave the call open.
  EXPECT_EQ(one_.Reply(call, "[]"), T1000_E_INVALID);
  EXPECT_EQ(one_.Reply(call, "{}", 7), T1000_E_INVALID);
  EXPECT_EQ(one_.Reply(call, "{}", T1000_ERROR), T1000_E_INVALID);
  EXPECT_EQ(one_.Reply(call, R"({"code":"no-disk","message":"Buy one."})",
                       T1000_ERROR),
            T1000_OK);
  EXPECT_EQ(one_.Reply(call, "{}"), T1000_E_NO_CALL);
  EXPECT_TRUE(journal_.WaitFor("one.run no-disk"));
  EXPECT_EQ(one_.last_caller, "person Ann");
}

TEST_F(PluginHostTest, GivesEachEventOnceToThoseWhoSubscribed) {
  one_.start = [&] {
    one_.Subscribe("test.a");
    return one_.Subscribe("test.");
  };
  one_.on_event = [&](const std::string& name, const std::string& json) {
    journal_.Add("one " + name + WithoutTime(json));
  };
  two_.on_event = [&](const std::string&, const std::string&) {
    ADD_FAILURE();
  };
  ASSERT_NO_FATAL_FAILURE(StartTwo());
  Emit("test.a");
  Emit("other.a");
  Emit("test.b");
  WaitForCore();
  host_.Stop();
  EXPECT_EQ(journal_.Lines(), (Lines{"one test.a{}", "one test.b{}"}));
}

TEST_F(PluginHostTest, DropsTheOldestEventsOfAPluginThatIsBusy) {
  std::promise<void> busy;
  std::promise<void> go_on;
  one_.start = [&] {
    one_.Register("one.run");
    return one_.Subscribe("test.");
  };
  one_.on_event = [&](const std::string& name, const std::string& json) {
    journal_.Add(name + (name == "events.dropped" ? json : WithoutTime(json)));
    if (name == "test.first") {
      busy.set_value();
      go_on.get_future().wait();
    }
  };
  one_.on_command = [&](uint64_t call, const std::string&, const std::string&) {
    journal_.Add("command");
    one_.Reply(call, "{}");
  };
  ASSERT_NO_FATAL_FAILURE(StartOne());
  Emit("test.first");
  busy.get_future().wait();
  CallFromOutside("one.run");
  for (size_t i = 0; i < kMaxWaitingEvents + 3; ++i) {
    Emit("test." + std::to_string(i));
  }
  WaitForCore();
  go_on.set_value();
  host_.Stop();
  const Lines lines = journal_.Lines();
  // The command's answer comes from the core thread, at any place in between.
  Lines seen;
  for (const std::string& line : lines) {
    if (line != "one.run {}") {
      seen.push_back(line);
    }
  }
  ASSERT_EQ(seen.size(), kMaxWaitingEvents + 3);
  EXPECT_EQ(seen[1], "command");
  EXPECT_EQ(seen[2], "events.dropped{\"count\":3}");
  EXPECT_EQ(seen[3], "test.3{}");
  EXPECT_EQ(seen.back(),
            "test." + std::to_string(kMaxWaitingEvents + 2) + "{}");
}

TEST_F(PluginHostTest, TellsWhenAnEventHappenedAndDropsNoEndOrBlindfold) {
  std::promise<void> busy;
  std::promise<void> go_on;
  one_.start = [&] { return one_.Subscribe(""); };
  std::vector<int64_t> times;
  one_.on_event = [&](const std::string& name, const std::string& json) {
    if (!name.starts_with("test.")) {
      journal_.Add(name);
    } else {
      times.push_back(Json::parse(json)["time_us"]);
    }
    if (name == "test.first") {
      busy.set_value();
      go_on.get_future().wait();
    }
  };
  ASSERT_NO_FATAL_FAILURE(StartOne());
  const int64_t before = MachineTime();
  Emit("test.first");
  busy.get_future().wait();
  Emit("blindfold.on");
  Emit("tab.ended");
  Emit("session.ended");
  for (size_t i = 0; i < kMaxWaitingEvents + 3; ++i) {
    Emit("test.more");
  }
  Emit("blindfold.off");
  WaitForCore();
  const int64_t after = MachineTime();
  go_on.set_value();
  host_.Stop();
  EXPECT_EQ(journal_.Lines(),
            (Lines{"blindfold.on", "tab.ended", "session.ended",
                   "events.dropped", "blindfold.off"}));
  ASSERT_EQ(times.size(), kMaxWaitingEvents + 1);
  EXPECT_LE(before, times.front());
  EXPECT_TRUE(std::is_sorted(times.begin(), times.end()));
  EXPECT_LE(times.back(), after);
}

TEST_F(PluginHostTest, EndsOpenCallsInBothDirections) {
  one_.start = [&] { return one_.Register("one.run"); };
  one_.on_command = [&](uint64_t, const std::string&, const std::string&) {
    journal_.Add("one got the call");
  };
  one_.stop = [&] { journal_.Add("one stops"); };
  two_.start = [&] {
    two_.Call("core.never", "{}", [&](const std::string& answer) {
      journal_.Add("two: core.never " + CodeOf(answer));
    });
    return two_.Call("one.run", "{}", [&](const std::string& answer) {
      journal_.Add("two: one.run " + CodeOf(answer));
      EXPECT_EQ(two_.Call("core.echo", "{}",
                          [](const std::string&) { ADD_FAILURE(); }),
                T1000_E_NOT_RUNNING);
    });
  };
  two_.stop = [&] { journal_.Add("two stops"); };
  ASSERT_NO_FATAL_FAILURE(StartTwo());
  EXPECT_TRUE(journal_.WaitFor("one got the call"));
  CallFromOutside("core.never");
  host_.Stop();
  WaitForCore();
  EXPECT_EQ(journal_.Lines(),
            (Lines{"one got the call", "two: core.never shutting-down",
                   "two: one.run shutting-down", "two stops", "one stops",
                   "core.never shutting-down"}));
}

TEST_F(PluginHostTest, MayAnswerInStopButNotAfterIt) {
  uint64_t first = 0;
  uint64_t second = 0;
  one_.start = [&] { return one_.Register("one.run"); };
  one_.on_command = [&](uint64_t call, const std::string&, const std::string&) {
    if (first == 0) {
      first = call;
    } else {
      second = call;
      journal_.Add("got both");
    }
  };
  one_.stop = [&] {
    EXPECT_EQ(one_.Reply(first, "{\"late\":true}"), T1000_OK);
    EXPECT_EQ(one_.Subscribe(""), T1000_E_NOT_RUNNING);
    EXPECT_EQ(one_.Register("one.new"), T1000_E_NOT_RUNNING);
  };
  ASSERT_NO_FATAL_FAILURE(StartOne());
  CallFromOutside("one.run");
  CallFromOutside("one.run");
  EXPECT_TRUE(journal_.WaitFor("got both"));
  host_.Stop();
  WaitForCore();
  EXPECT_EQ(journal_.Lines(), (Lines{"got both", "one.run {\"late\":true}",
                                     "one.run shutting-down"}));
  EXPECT_EQ(one_.Reply(second, "{}"), T1000_E_NOT_RUNNING);
  EXPECT_EQ(
      one_.Call("core.echo", "{}", [](const std::string&) { ADD_FAILURE(); }),
      T1000_E_NOT_RUNNING);
  one_.Log("still here");
  EXPECT_EQ(log_.Lines().back(), "[one] still here");
}

TEST_F(PluginHostTest, SaysWhyAPluginDoesNotStart) {
  one_.stop = [&] { journal_.Add("one stops"); };
  two_.start = [&] {
    two_.Call("core.echo", "{}", [](const std::string&) { ADD_FAILURE(); });
    two_.SetError("no disk");
    return T1000_E_FAILED;
  };
  two_.stop = [] { ADD_FAILURE(); };
  three_.create = [] {
    ADD_FAILURE();
    return T1000_OK;
  };
  EXPECT_EQ(Start({one, two, three}),
            "Cannot use the plugin /plugins/two.so: start() failed: no disk.");
  WaitForCore();
  EXPECT_EQ(two_.Subscribe(""), T1000_E_NOT_RUNNING);
  EXPECT_EQ(journal_.Lines(), Lines());
  host_.Stop();
  EXPECT_EQ(journal_.Lines(), Lines{"one stops"});
}

TEST_F(PluginHostTest, SaysWhyAPluginIsNotCreated) {
  one_.create = [] { return -77; };
  one_.start = [] {
    ADD_FAILURE();
    return T1000_OK;
  };
  EXPECT_EQ(Start({one}),
            "Cannot use the plugin /plugins/one.so: create() failed with "
            "status -77 and gave no reason.");
}

TEST_F(PluginHostTest, RefusesTwoPluginsWithOneId) {
  one_.create = [] {
    ADD_FAILURE();
    return T1000_OK;
  };
  PluginSource other = one;
  other.path = "/plugins/copy.so";
  EXPECT_EQ(Start({one, two, other}),
            "Cannot use the plugin /plugins/copy.so: its ID \"one\" is also "
            "that of /plugins/one.so.");
}

TEST_F(PluginHostTest, CompletesEveryAcceptedCallOnceWhileItStops) {
  constexpr int kThreads = 3;
  constexpr int kCalls = 200;
  std::atomic<int> accepted = 0;
  std::atomic<int> completed = 0;
  std::atomic<bool> stopped = false;
  one_.start = [&] { return one_.Register("one.run"); };
  one_.on_command = [&](uint64_t call, const std::string&, const std::string&) {
    // Half of the answers come from another thread, and maybe too late.
    if (call % 2 == 0) {
      one_.Reply(call, "{}");
    } else {
      core_.queue()->Post([this, call] { one_.Reply(call, "{}"); });
    }
  };
  two_.stop = [&] { stopped = true; };
  ASSERT_NO_FATAL_FAILURE(StartTwo());
  std::vector<std::thread> callers;
  for (int i = 0; i < kThreads; ++i) {
    callers.emplace_back([&] {
      for (int call = 0; call < kCalls; ++call) {
        const t1000_status status = two_.Call(
            call % 3 ? "one.run" : "core.never", "{}", [&](const std::string&) {
              EXPECT_FALSE(stopped);
              ++completed;
            });
        if (status == T1000_OK) {
          ++accepted;
        } else {
          EXPECT_EQ(status, T1000_E_NOT_RUNNING);
        }
        two_.Log("busy");
      }
    });
  }
  EXPECT_TRUE(log_.WaitFor("[two] busy"));
  host_.Stop();
  for (std::thread& caller : callers) {
    caller.join();
  }
  EXPECT_GT(accepted, 0);
  EXPECT_EQ(completed, accepted);
}

TEST_F(PluginHostTest, RunsARealPluginWrittenInC) {
  // The commands visit.c uses, with answers from the test.
  const auto answer = [this](const std::string& name, const Json& schema,
                             const Json& value) {
    EXPECT_FALSE(registry_->Register(
        {name, "", schema,
         [this, value](const CommandCall& call, CommandDone reply) {
           journal_.Add(call.command + " " + ToText(call.parameters));
           CommandResult result;
           result.value = value;
           reply(result);
         }}));
  };
  const auto strings = [](const std::vector<std::string>& names) {
    Json schema = EmptySchema();
    for (const std::string& name : names) {
      schema["properties"][name] = {{"type", "string"}};
    }
    return schema;
  };
  answer("session.open", strings({"name"}), {{"session", "s-1"}});
  answer("tab.open", strings({"session"}), {{"tab", "t-1"}});
  answer("tab.goto", strings({"tab", "url"}), {{"title", "A page"}});
  answer("session.close", strings({"session"}), Json::object());
  const LoadedSources loaded =
      LoadPlugins({{std::string(T1000_TEST_PLUGINS) + "/visit_c.so",
                    {{"url", "http://a/"}}}});
  ASSERT_EQ(loaded.error, "");
  ASSERT_EQ(Start(loaded.sources), "");
  EXPECT_TRUE(log_.WaitFor("[visit-c] visited: result {\"title\":\"A page\"}"));
  Emit("tab.test");
  EXPECT_TRUE(log_.WaitForStart("[visit-c] event: tab.test {\"time_us\":"));
  registry_->Call("outside", Caller{"Ann"}, "visit-c.run",
                  {{"url", "http://b/"}}, [this](const CommandResult& result) {
                    journal_.Add("answer " + ToText(result.value));
                  });
  EXPECT_TRUE(journal_.WaitFor("answer {\"title\":\"A page\"}"));
  EXPECT_TRUE(
      journal_.WaitFor("tab.goto {\"tab\":\"t-1\",\"url\":\"http://b/\"}"));
  host_.Stop();
  EXPECT_EQ(log_.Lines().back(), "[visit-c] stopped");
}

}  // namespace
}  // namespace t1000
