// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Plugins written with t1000/plugin.hpp, in the real plugin host.
#include "t1000/plugin.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <stdexcept>
#include <string>

#include "journal.h"
#include "plugins/host.h"

namespace {

// What the plugin under test does, chosen by its configuration.
class TestPlugin final : public t1000::plugin::Plugin {
 public:
  TestPlugin(t1000::plugin::Host host, std::string_view config)
      : host_(host), config_(config) {
    ThrowIf("constructor");
  }
  ~TestPlugin() override { host_.LogInfo("destroyed"); }

  void Start() override {
    ThrowIf("start");
    using t1000::plugin::Require;
    Require(host_.Subscribe("test."), "subscribe");
    const char* const schema =
        R"({"type":"object","properties":{},"additionalProperties":false})";
    Require(host_.RegisterCommand("cpp.ok", "", schema), "register");
    Require(host_.RegisterCommand("cpp.throw", "", schema), "register");
    Require(host_.Call("cpp.ok", "{}",
                       [host = host_](const t1000::plugin::Outcome& outcome) {
                         host.LogInfo("completed " + std::string(outcome.json) +
                                      (outcome.ok ? " ok" : " failed"));
                         throw 7;
                       }),
            "call");
  }
  void Stop() override { throw std::runtime_error("stop"); }
  void OnEvent(std::string_view name, std::string_view) override {
    throw std::runtime_error(std::string(name));
  }
  void OnCommand(uint64_t call,
                 std::string_view command,
                 std::string_view,
                 const t1000_caller& caller) override {
    host_.LogInfo("called by " +
                  std::string(t1000::plugin::View(caller.label)));
    if (command == "cpp.throw") {
      throw std::runtime_error("command");
    }
    host_.Reply(call, "{\"a\":1}");
  }

 private:
  void ThrowIf(const std::string& place) const {
    if (config_.find(place) != std::string::npos) {
      throw std::runtime_error("thrown in " + place);
    }
  }

  const t1000::plugin::Host host_;
  const std::string config_;
};

}  // namespace

T1000_EXPORT_PLUGIN(TestPlugin, "cpp", "1.0")

namespace t1000 {
namespace {

class PluginHppTest : public testing::Test {
 protected:
  ~PluginHppTest() override {
    host_.Stop();
    core_.Stop();
  }

  std::string Start(const std::string& throws_in) {
    return host_
        .Start({{"cpp.so", &t1000_plugin_entry, {{"throws_in", throws_in}}}})
        .value_or("");
  }

  Journal log_;
  CoreThread core_;
  const std::shared_ptr<EventBus> events_ =
      std::make_shared<EventBus>(core_.queue());
  const std::shared_ptr<CommandRegistry> registry_ =
      std::make_shared<CommandRegistry>(core_.queue(), events_);
  PluginHost host_{core_.queue(), registry_, events_,
                   [this](const std::string& line) { log_.Add(line); }};
};

TEST_F(PluginHppTest, KeepsExceptionsInsideThePlugin) {
  ASSERT_EQ(Start("nothing"), "");
  EXPECT_TRUE(log_.WaitFor("[cpp] completed {\"a\":1} ok"));
  EXPECT_TRUE(
      log_.WaitFor("[cpp] error: a completion threw: unknown exception"));
  core_.queue()->Post([this] { events_->Emit({"test.a", Json::object()}); });
  EXPECT_TRUE(log_.WaitFor("[cpp] error: OnEvent() threw: test.a"));
  EXPECT_TRUE(log_.WaitFor("[cpp] called by cpp"));
  registry_->Call("test", Caller{"Ann"}, "cpp.throw", Json::object(),
                  [this](const CommandResult& result) {
                    log_.Add("answer " + result.error->code);
                  });
  EXPECT_TRUE(log_.WaitFor("[cpp] error: OnCommand() threw: command"));
  EXPECT_TRUE(log_.WaitFor("[cpp] called by Ann"));
  EXPECT_TRUE(log_.WaitFor("answer failed"));
  host_.Stop();
  EXPECT_TRUE(log_.WaitFor("[cpp] error: Stop() threw: stop"));
  EXPECT_EQ(log_.Lines().back(), "[cpp] destroyed");
}

TEST_F(PluginHppTest, TurnsExceptionsAtTheStartIntoReasons) {
  EXPECT_EQ(Start("constructor"),
            "Cannot use the plugin cpp.so: create() failed: thrown in "
            "constructor.");
}

TEST_F(PluginHppTest, DestroysAPluginThatDoesNotStart) {
  EXPECT_EQ(Start("start"),
            "Cannot use the plugin cpp.so: start() failed: thrown in start.");
  EXPECT_EQ(log_.Lines().back(), "[cpp] destroyed");
}

TEST(ErrorJsonHppTest, EscapesText) {
  const std::string message = "a \"b\" \\ \n \x01 caf\xc3\xa9";
  const auto json = ParseJson(plugin::ErrorJson("no-disk", message));
  ASSERT_TRUE(json);
  EXPECT_EQ(*json, Json({{"code", "no-disk"}, {"message", message}}));
}

}  // namespace
}  // namespace t1000
