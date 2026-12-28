// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The whole service with real threads, an engine of the test and plugins inside
// the test program.
#include "serve/service.h"

#include <gtest/gtest.h>

#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "api_client.h"
#include "journal.h"
#include "scripted_plugin.h"
#include "temporary_directory.h"

namespace t1000 {
namespace {

// Opens at once. Closes at once too, or only when it is terminated.
class TestSession final : public EngineSession {
 public:
  TestSession(std::shared_ptr<TaskQueue> core,
              std::weak_ptr<EngineSessionEvents> events,
              bool stubborn,
              Journal& journal)
      : core_(std::move(core)),
        events_(std::move(events)),
        stubborn_(stubborn),
        journal_(journal) {
    Send([](EngineSessionEvents& receiver) { receiver.OnPrepared({}, {}); });
  }

  bool Accept() override {
    Send([](EngineSessionEvents& receiver) {
      receiver.OnStateChanged(std::string(kEngineStateActive));
    });
    return true;
  }
  bool CreateView(EngineViewId,
                  const ViewSize&,
                  std::shared_ptr<EngineViewStream>) override {
    return false;
  }
  bool AcceptPopup(EnginePopupId,
                   EngineViewId,
                   const ViewSize&,
                   std::shared_ptr<EngineViewStream>) override {
    return false;
  }
  void RefusePopup(EnginePopupId) override {}
  uint64_t Navigate(EngineViewId, const std::string&) override { return 0; }
  void ResizeView(EngineViewId, const ViewSize&) override {}
  void HandlePageRequests(std::weak_ptr<PageRequests>) override {}
  uint64_t SendInput(EngineViewId,
                     const std::string&,
                     uint64_t,
                     uint64_t,
                     const Input&) override {
    return 0;
  }
  void AnnounceClipboardChange() override {}
  uint64_t GoBack(EngineViewId) override { return 0; }
  uint64_t GoForward(EngineViewId) override { return 0; }
  uint64_t Reload(EngineViewId, bool) override { return 0; }
  void Stop(EngineViewId) override {}
  void OpenTools(EngineViewId,
                 std::shared_ptr<EngineToolsReceiver> receiver) override {
    receiver->OnToolsClosed();
  }
  bool SendToTools(EngineViewId, const std::string&) override { return false; }
  void CloseTools(EngineViewId) override {}
  void RequestPage(EngineViewId) override {}
  void DescribeAgain(EngineViewId) override {}
  void CatchUp(EngineViewId, uint64_t) override {}
  void StartClock(EngineViewId) override {}
  void StartSound(EngineViewId) override {}
  void CloseView(EngineViewId) override {}
  void Close() override {
    journal_.Add("close");
    if (!stubborn_) {
      End("closed");
    }
  }
  void Terminate() override {
    journal_.Add("terminate");
    End("terminated");
  }

 private:
  void Send(std::function<void(EngineSessionEvents&)> event) {
    core_->Post([events = events_, event = std::move(event)] {
      if (const auto receiver = events.lock()) {
        event(*receiver);
      }
    });
  }
  void End(const std::string& reason) {
    Send(
        [reason](EngineSessionEvents& receiver) { receiver.OnClosed(reason); });
  }

  const std::shared_ptr<TaskQueue> core_;
  const std::weak_ptr<EngineSessionEvents> events_;
  const bool stubborn_;
  Journal& journal_;
};

class TestEngine final : public Engine {
 public:
  TestEngine(std::shared_ptr<TaskQueue> core, bool stubborn, Journal& journal)
      : core_(std::move(core)), stubborn_(stubborn), journal_(journal) {}
  std::shared_ptr<EngineSession> StartSession(
      const EngineSessionOptions&,
      std::weak_ptr<EngineSessionEvents> events) override {
    return std::make_shared<TestSession>(core_, std::move(events), stubborn_,
                                         journal_);
  }
  bool OffersWriteProtection() const override { return true; }

 private:
  const std::shared_ptr<TaskQueue> core_;
  const bool stubborn_;
  Journal& journal_;
};

class ServiceTest : public testing::Test {
 protected:
  void SetUp() override {
    ScriptedEntry<1>::plugin = &plugin_;
    plugin_.start = [this] { return plugin_.Subscribe("session.ended"); };
    plugin_.on_event = [this](const std::string& name, const std::string&) {
      journal_.Add(name);
    };
    plugin_.stop = [this] { journal_.Add("plugin stops"); };
  }

  void Start(bool stubborn = false) {
    // So long that only ForceSessions() can end a stubborn session.
    options_.close_limit = std::chrono::hours(1);
    service_ = std::make_unique<Service>(
        [this, stubborn](std::shared_ptr<TaskQueue> core) {
          return std::make_shared<TestEngine>(std::move(core), stubborn,
                                              journal_);
        },
        options_, [](const std::string&) {});
    ASSERT_EQ(service_->Start({{"one.so", &ScriptedEntry<1>::kEntry, {}}}),
              std::nullopt);
  }

  // The answer to a command the plugin calls.
  Json Call(const std::string& command,
            const Json& parameters = Json::object()) {
    std::promise<std::string> answer;
    const t1000_status status = plugin_.Call(
        command, ToText(parameters),
        [&answer](const std::string& text) { answer.set_value(text); });
    if (status != T1000_OK) {
      ADD_FAILURE() << command << " refused with status " << status;
      return {};  // There will be no answer.
    }
    const std::string text = answer.get_future().get();
    const std::string error = "error ";
    return *ParseJson(text.starts_with(error) ? text.substr(error.size())
                                              : text);
  }

  Journal journal_;
  ScriptedPlugin plugin_;
  SessionManagerOptions options_;
  std::unique_ptr<Service> service_;
};

using Lines = std::vector<std::string>;

TEST(SessionOptionsFromTest, TakesTheConfiguredValues) {
  Config config;
  config.idle_timeout = std::chrono::minutes(7);
  config.max_sessions = 3;
  config.pointer = PointerStyle::kNatural;
  config.certificates = {{"nas.example", AddressScope::kAny, ""}};
  const SessionManagerOptions options = SessionOptionsFrom(config);
  EXPECT_EQ(options.idle_timeout, std::chrono::minutes(7));
  EXPECT_EQ(options.certificates, config.certificates);
  EXPECT_EQ(options.max_sessions, 3u);
  EXPECT_EQ(options.pointer, PointerStyle::kNatural);
}

TEST_F(ServiceTest, GivesPluginsTheCommandsAndEventsOfSessions) {
  options_.max_sessions = 1;
  ASSERT_NO_FATAL_FAILURE(Start());
  const std::string session = Call("session.open")["session"];
  EXPECT_EQ(Call("session.open")["code"], "too-many-sessions");
  EXPECT_EQ(Call("session.list")["sessions"][0]["session"], session);
  EXPECT_EQ(Call("session.close", {{"session", session}})["forced"], false);
  EXPECT_TRUE(journal_.WaitFor("session.ended"));
}

TEST_F(ServiceTest, ListsTheCommands) {
  Start();
  EXPECT_EQ(plugin_.Register("one.run"), T1000_OK);
  std::vector<std::string> names;
  const Json list = Call("command.list");
  for (const Json& command : list["commands"]) {
    names.push_back(command["name"]);
  }
  EXPECT_EQ(names, (Lines{"blindfold.off",
                          "blindfold.on",
                          "certificate.accept",
                          "clipboard.read",
                          "clipboard.write",
                          "command.list",
                          "console.read",
                          "download.list",
                          "download.read",
                          "download.remove",
                          "element.read",
                          "events.read",
                          "files.answer",
                          "files.refuse",
                          "help.ask",
                          "help.give-back",
                          "help.status",
                          "help.take",
                          "help.withdraw",
                          "login.answer",
                          "network.list",
                          "network.read",
                          "one.run",
                          "page.act",
                          "page.click",
                          "page.drag",
                          "page.measure",
                          "page.move",
                          "page.press",
                          "page.read",
                          "page.run",
                          "page.screenshot",
                          "page.scroll",
                          "page.type",
                          "popup.accept",
                          "popup.refuse",
                          "session.close",
                          "session.list",
                          "session.open",
                          "session.protection",
                          "tab.back",
                          "tab.close",
                          "tab.emulate",
                          "tab.forward",
                          "tab.goto",
                          "tab.open",
                          "tab.reload",
                          "tab.resize",
                          "tab.stop",
                          "wait"}));
}

TEST_F(ServiceTest, StopsThePluginsBeforeTheSessions) {
  ASSERT_NO_FATAL_FAILURE(Start());
  Call("session.open");
  service_->Stop();
  EXPECT_EQ(journal_.Lines(), (Lines{"plugin stops", "close"}));
}

TEST_F(ServiceTest, OffersTheSameToOtherPrograms) {
  const TemporaryDirectory runtime;
  Start();
  plugin_.Subscribe("caller.");
  ASSERT_EQ(service_->OfferApi({}, {runtime.path()}), std::nullopt);
  UnixTestClient client(runtime.path() / "t1000/api.sock");
  client.SayHello("a");
  const Json session = client.Ask({{"id", 1}, {"method", "session.open"}});
  EXPECT_EQ(Call("session.list")["sessions"][0]["session"],
            session["result"]["session"]);
  UnixTestClient(runtime.path() / "t1000/api.sock").SayHello("b");
  EXPECT_TRUE(journal_.WaitFor("caller.gone"));
  service_->Stop();
  EXPECT_EQ(client.Read(), std::nullopt);
}

TEST_F(ServiceTest, EndsTheCallsOfOtherProgramsWhenItStops) {
  const TemporaryDirectory runtime;
  Start();
  plugin_.on_command = [this](uint64_t, const std::string&,
                              const std::string&) { journal_.Add("called"); };
  EXPECT_EQ(plugin_.Register("one.run"), T1000_OK);
  ASSERT_EQ(service_->OfferApi({}, {runtime.path()}), std::nullopt);
  UnixTestClient client(runtime.path() / "t1000/api.sock");
  client.SayHello("a");
  client.Send({{"id", 1}, {"method", "one.run"}});
  EXPECT_TRUE(journal_.WaitFor("called"));
  service_->Stop();
  EXPECT_EQ(client.Read().value_or(Json())["error"]["data"]["code"],
            "shutting-down");
  EXPECT_EQ(client.Read(), std::nullopt);
}

TEST_F(ServiceTest, SaysWhyItCannotOfferTheApi) {
  Start();
  const auto problem = service_->OfferApi({}, {"/no/such"});
  EXPECT_TRUE(problem &&
              problem->starts_with("Cannot offer the public API: cannot use "))
      << problem.value_or("");
}

TEST_F(ServiceTest, ForceEndsSessionsThatDoNotClose) {
  ASSERT_NO_FATAL_FAILURE(Start(true));
  Call("session.open");
  Call("session.open");
  std::future<void> stopped =
      std::async(std::launch::async, [this] { service_->Stop(); });
  EXPECT_TRUE(journal_.WaitFor("close"));
  service_->ForceSessions();
  stopped.get();
  EXPECT_EQ(journal_.Lines(), (Lines{"plugin stops", "close", "close",
                                     "terminate", "terminate"}));
}

TEST_F(ServiceTest, ForceWorksWhileAPluginIsStillStopping) {
  std::promise<void> go_on;
  plugin_.stop = [&] {
    journal_.Add("plugin stops");
    go_on.get_future().wait();
  };
  ASSERT_NO_FATAL_FAILURE(Start(true));
  Call("session.open");
  std::future<void> stopped =
      std::async(std::launch::async, [this] { service_->Stop(); });
  EXPECT_TRUE(journal_.WaitFor("plugin stops"));
  service_->ForceSessions();
  EXPECT_TRUE(journal_.WaitFor("terminate"));
  go_on.set_value();
  stopped.get();
}

}  // namespace
}  // namespace t1000
