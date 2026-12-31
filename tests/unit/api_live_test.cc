// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/live.h"

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "api/server.h"
#include "api_client.h"
#include "api_web_client.h"
#include "commands/help_commands.h"
#include "commands/session_guard.h"
#include "live_test.h"
#include "temporary_directory.h"

namespace t1000 {
namespace {

class LiveTabsTest : public LiveTest {};

TEST_F(LiveTabsTest, KnowsItsMethods) {
  EXPECT_TRUE(LiveTabs::IsMethod("pictures.subscribe"));
  EXPECT_TRUE(LiveTabs::IsMethod("pictures.next"));
  EXPECT_TRUE(LiveTabs::IsMethod("sound.subscribe"));
  EXPECT_TRUE(LiveTabs::IsMethod("sound.unsubscribe"));
  EXPECT_FALSE(LiveTabs::IsMethod("pictures.fly"));
  EXPECT_FALSE(LiveTabs::IsMethod("sound.next"));
  EXPECT_FALSE(LiveTabs::IsMethod("session.list"));
}

TEST_F(LiveTabsTest, ShowsATab) {
  OpenTab();
  GoTo("A page");
  Draw(1280, 800);
  const LiveClient ann = Client(kPerson);
  const CallAnswer answer = Do(ann, "pictures.subscribe", {{"tab", tab_}});
  EXPECT_EQ(answer.value(), Json({{"subscription", 1}, {"format", "bgra"}}));
  EXPECT_EQ(Said(kPerson), Lines{"picture"});
  DrawLater();
  EXPECT_EQ(Said(kPerson), Lines{});
  Next(ann, 1);
  EXPECT_EQ(Said(kPerson), Lines{"picture"});
}

TEST_F(LiveTabsTest, TellsOnlyPeopleTheNumberOfThePage) {
  OpenTab();
  GoTo("A page");
  Draw(1280, 800);
  for (const Caller& caller : {kPerson, kAgent}) {
    std::vector<Json> pictures;
    LiveClient client = Client(caller);
    client.send = [&pictures](const ApiMessage& message) {
      const Json json = *ParseJson(message->data);
      if (json["method"] == "picture") {
        pictures.push_back(json["params"]);
      }
    };
    Watch(client);
    ASSERT_EQ(pictures.size(), 1u);
    EXPECT_EQ(pictures[0].contains("document"),
              caller.kind == CallerKind::kPerson);
    live_->Forget(caller);
  }
}

TEST_F(LiveTabsTest, SaysWhyItCannotShowATab) {
  const LiveClient ann = Client(kPerson);
  EXPECT_EQ(Do(ann, "pictures.subscribe", {{"tab", "none"}}).code(),
            "unknown-tab");
  EXPECT_EQ(Do(ann, "pictures.subscribe", Json::object()).code(),
            "bad-parameters");
  EXPECT_EQ(Do(ann, "pictures.next", {{"subscription", 1}}).code(),
            "unknown-subscription");
  OpenTab();
  Ask("session.close", {{"session", session_}});
  Engine().OnClosed("closed");
  Run();
  EXPECT_EQ(Do(ann, "pictures.subscribe", {{"tab", tab_}}).code(),
            "session-ended");
}

TEST_F(LiveTabsTest, LendsAtMostThreePictures) {
  OpenTab();
  GoTo("A page");
  const LiveClient ann = Client(kPerson);
  const uint64_t id = Watch(ann);
  for (int i = 0; i < 5; ++i) {
    Next(ann, id);
    DrawLater();
  }
  EXPECT_EQ(Said(kPerson).size(), 3u);
  Do(ann, "pictures.release", {{"subscription", id}, {"picture", 9}});
  EXPECT_EQ(Said(kPerson).size(), 0u) << "it does not have that one";
  Do(ann, "pictures.release", {{"subscription", id}, {"picture", 2}});
  EXPECT_EQ(Said(kPerson), Lines{"picture"});
}

TEST_F(LiveTabsTest, CountsLentPicturesAlsoAfterTheirSubscription) {
  OpenTab();
  GoTo("A page");
  Draw(1280, 800);
  const LiveClient ann = Client(kPerson);
  for (int i = 0; i < 3; ++i) {
    const uint64_t id = Watch(ann);
    Do(ann, "pictures.unsubscribe", {{"subscription", id}});
  }
  EXPECT_EQ(Said(kPerson).size(), 3u);
  Watch(ann);
  EXPECT_EQ(Said(kPerson), Lines{});
  Do(ann, "pictures.release", {{"subscription", 1}, {"picture", 1}});
  EXPECT_EQ(Said(kPerson), Lines{"picture"});
}

TEST_F(LiveTabsTest, DoesNotLendOnTheWebSocket) {
  OpenTab();
  GoTo("A page");
  const LiveClient ann = Client(kPerson, false);
  const uint64_t id = Watch(ann);
  for (int i = 0; i < 5; ++i) {
    DrawLater();
    Next(ann, id);
  }
  EXPECT_EQ(Said(kPerson).size(), 5u);
}

class LiveSoundTest : public LiveTest {
 protected:
  void SetUp() override {
    OpenTab();
    GoTo("A page");
    Pass(std::chrono::seconds(1));  // So that no time is 0.
  }

  // Returns the subscription.
  uint64_t Listen(const LiveClient& client) {
    const CallAnswer answer = Do(client, "sound.subscribe", {{"tab", tab_}});
    EXPECT_EQ(answer.code(), "");
    return answer.value().value("subscription", 0);
  }

  // The tab plays this right now.
  void Play() {
    SoundInfo info;
    info.time_us = Now();
    info.clock = session_clock_;
    info.rate = 48000;
    info.channels = info.frames = 1;
    engine->sessions[0]->streams[0]->OnSound(info,
                                             [](std::vector<float>& samples) {
                                               samples = {0.5F};
                                               return true;
                                             });
    Run();
  }
};

TEST_F(LiveSoundTest, LetsAClientListenUntilItHasEnough) {
  const LiveClient ann = Client(kPerson);
  Play();
  const uint64_t pictures = Watch(ann);
  const uint64_t id = Listen(ann);
  EXPECT_NE(id, pictures) << "the client could not tell them apart";
  EXPECT_EQ(Asked("start sound"), 1);
  EXPECT_EQ(Said(kPerson), Lines{});
  Play();
  EXPECT_EQ(Said(kPerson), Lines{"sound"});
  EXPECT_EQ(Do(ann, "sound.unsubscribe", {{"subscription", pictures}}).code(),
            "unknown-subscription");
  EXPECT_EQ(Do(ann, "sound.unsubscribe", {{"subscription", id}}).code(), "");
  EXPECT_EQ(Do(ann, "sound.unsubscribe", {{"subscription", id}}).code(),
            "unknown-subscription");
  Play();
  EXPECT_EQ(Said(kPerson), Lines{});
}

TEST_F(LiveSoundTest, EndsWithTheTabAndWithTheClient) {
  const LiveClient ann = Client(kPerson);
  Listen(ann);
  live_->Forget(kPerson);
  Play();
  EXPECT_EQ(Said(kPerson), Lines{});
  const uint64_t id = Listen(ann);
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(Said(kPerson), Lines{"sound.ended"});
  EXPECT_EQ(Do(ann, "sound.unsubscribe", {{"subscription", id}}).code(),
            "unknown-subscription");
}

TEST_F(LiveSoundTest, SaysWhyThereIsNoSound) {
  const LiveClient ann = Client(kPerson);
  EXPECT_EQ(Do(ann, "sound.unsubscribe", {{"subscription", 1}}).code(),
            "unknown-subscription");
  EXPECT_EQ(Do(ann, "sound.subscribe", {{"tab", "none"}}).code(),
            "unknown-tab");
  EXPECT_EQ(Do(ann, "sound.subscribe", Json::object()).code(),
            "bad-parameters");
  Ask("session.close", {{"session", session_}});
  Engine().OnClosed("closed");
  Run();
  EXPECT_EQ(Do(ann, "sound.subscribe", {{"tab", tab_}}).code(),
            "session-ended");
}

TEST_F(LiveSoundTest, OnlyPeopleGoOnHearingDuringABlindfold) {
  const LiveClient ann = Client(kPerson);
  const LiveClient claude = Client(kAgent);
  Listen(ann);
  Listen(claude);
  Play();
  EXPECT_EQ(Said(kPerson), Lines{"sound"});
  EXPECT_EQ(Said(kAgent), Lines{"sound"});
  Blindfold(true);
  Play();
  EXPECT_EQ(Said(kPerson), Lines{"sound"});
  EXPECT_EQ(Do(claude, "sound.subscribe", {{"tab", tab_}}).code(),
            "blindfolded");
  Blindfold(false);
  // The page has made this before it is played. The end was 1 ms ago.
  Pass(kSoundMadeAhead - std::chrono::milliseconds(1));
  Play();
  EXPECT_EQ(Said(kPerson), Lines{"sound"});
  EXPECT_EQ(Said(kAgent), Lines{});
  Pass(std::chrono::milliseconds(2));
  Play();
  EXPECT_EQ(Said(kAgent), Lines{"sound"});
}

TEST_F(LiveSoundTest, AsksForTheClockThatItNeedsAfterABlindfold) {
  const LiveClient claude = Client(kAgent);
  Blindfold(true);
  Blindfold(false);
  Pass(std::chrono::seconds(1));
  session_clock_ = std::make_shared<SessionClock>();
  const long before = Asked("start clock");
  Listen(claude);
  Play();
  Play();
  EXPECT_EQ(Said(kAgent), Lines{});
  EXPECT_EQ(Asked("start clock"), before + 1) << "it takes a moment";
  Pass(std::chrono::milliseconds(50));
  Play();
  EXPECT_EQ(Asked("start clock"), before + 2) << "the first one may fail";
  session_clock_->Set(0, 0);
  Play();
  EXPECT_EQ(Said(kAgent), Lines{"sound"});
}

// Pictures take a while to be made.
class SlowPicturesTest : public LiveTest {
 protected:
  void SetUp() override {
    MakePicturesOn(slow_);
    OpenTab();
    GoTo("A page");
    Draw(1280, 800);
  }
  void WatchFourTimes(const LiveClient& client) {
    for (int i = 0; i < 4; ++i) {
      Watch(client);
    }
  }
  // All that are being made now are ready.
  void Finish() {
    slow_->RunDue();
    Run();
  }

  const std::shared_ptr<TaskQueue> slow_ = std::make_shared<TaskQueue>();
};

TEST_F(SlowPicturesTest, LendsAtMostThreeToAllSubscriptions) {
  const LiveClient ann = Client(kPerson);
  WatchFourTimes(ann);
  Finish();
  Finish();
  EXPECT_EQ(Said(kPerson).size(), 3u);
  Do(ann, "pictures.release", {{"subscription", 1}, {"picture", 1}});
  Finish();
  EXPECT_EQ(Said(kPerson), Lines{"picture"});
}

TEST_F(SlowPicturesTest, ASubscriptionThatEndsLeavesItsRoomToTheOthers) {
  const LiveClient ann = Client(kPerson);
  WatchFourTimes(ann);
  Do(ann, "pictures.unsubscribe", {{"subscription", 2}});
  Finish();
  Finish();
  EXPECT_EQ(Said(kPerson).size(), 3u);
}

TEST_F(SlowPicturesTest, OnlyFilesAreCounted) {
  WatchFourTimes(Client(kPerson, false));
  Finish();
  EXPECT_EQ(Said(kPerson).size(), 4u);
}

TEST_F(LiveTabsTest, OnlyPeopleSeeUnderABlindfold) {
  describes_again_ = false;
  OpenTab();
  GoTo("A page");
  const LiveClient ann = Client(kPerson);
  const LiveClient claude = Client(kAgent);
  Watch(ann);
  Watch(claude);
  Blindfold(true, kPerson);
  DrawLater();
  EXPECT_EQ(Said(kPerson), Lines{"picture"});
  EXPECT_EQ(Said(kAgent), Lines{});
  EXPECT_EQ(Do(claude, "pictures.subscribe", {{"tab", tab_}}).code(),
            "blindfolded");
  Blindfold(false, kPerson);
  EXPECT_EQ(Said(kAgent), Lines{}) << "it was drawn under the blindfold";
  EXPECT_GT(Asked("describe again"), 0) << "or nothing new might ever come";
  Pass(std::chrono::milliseconds(1));
  DrawLater();
  EXPECT_EQ(Said(kAgent), Lines{"picture"});
}

TEST_F(LiveTabsTest, GivingBackEndsTheBlindfoldForWhoWatches) {
  describes_again_ = false;
  OpenTab();
  GoTo("A page");
  Watch(Client(kAgent));
  Ask("help.ask", {{"session", session_}, {"reason", "Log in."}});
  CallAs(kPerson, "control.take", {{"session", session_}});
  Blindfold(true, kPerson);
  DrawLater();
  EXPECT_EQ(Said(kAgent), Lines{});
  CallAs(kPerson, "control.give", {{"session", session_}});
  EXPECT_EQ(Said(kAgent), Lines{});
  Pass(std::chrono::milliseconds(1));
  DrawLater();
  EXPECT_EQ(Said(kAgent), Lines{"picture"});
}

TEST_F(LiveTabsTest, AnAgentThatComesLaterGetsNoPrivatePictureEither) {
  describes_again_ = false;
  OpenTab();
  GoTo("A page");
  Blindfold(true);
  DrawLater();
  Blindfold(false);
  Pass(std::chrono::minutes(5));
  Watch(Client(kAgent));
  EXPECT_EQ(Said(kAgent), Lines{});
  // People see it: for them there was no blindfold.
  Watch(Client(kPerson));
  EXPECT_EQ(Said(kPerson), Lines{"picture"});
  DrawLater();
  EXPECT_EQ(Said(kAgent), Lines{"picture"});
}

TEST_F(LiveTabsTest, APictureThatComesLateIsStillPrivate) {
  describes_again_ = false;
  OpenTab();
  GoTo("A page");
  Watch(Client(kAgent));
  Blindfold(true);
  Blindfold(false);
  Pass(std::chrono::milliseconds(10));
  Draw(1280, 800, 1, 0, std::chrono::milliseconds(20));
  EXPECT_EQ(Said(kAgent), Lines{});
  Draw(1280, 800, 1, 0, std::chrono::milliseconds(5));
  EXPECT_EQ(Said(kAgent), Lines{"picture"});
}

TEST_F(LiveTabsTest, WaitsUntilTheEngineKnowsWhenAPictureWasDrawn) {
  describes_again_ = false;
  OpenTab();
  GoTo("A page");
  session_clock_ = std::make_shared<SessionClock>();
  Watch(Client(kAgent));
  Blindfold(true);
  Blindfold(false);
  Pass(std::chrono::seconds(1));
  DrawLater();
  EXPECT_EQ(Said(kAgent), Lines{});
  EXPECT_GT(Asked("start clock"), 0);
  session_clock_->Set(0, 0);
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(Said(kAgent), Lines{"picture"});
}

TEST_F(LiveTabsTest, SaysThatTheTabIsGone) {
  OpenTab();
  const LiveClient ann = Client(kPerson);
  const uint64_t id = Watch(ann);
  Ask("tab.close", {{"tab", tab_}});
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(Said(kPerson), Lines{"pictures.ended"});
  EXPECT_EQ(Do(ann, "pictures.next", {{"subscription", id}}).code(),
            "unknown-subscription");
}

TEST_F(LiveTabsTest, ChangesTheSizeOfPictures) {
  OpenTab();
  GoTo("A page");
  Draw(1280, 800);
  const LiveClient ann = Client(kPerson);
  const uint64_t id = Watch(ann);
  Next(ann, id);
  Pass(std::chrono::seconds(1));
  Said(kPerson);
  EXPECT_EQ(
      Do(ann, "pictures.change", {{"subscription", id}, {"max_width", 640}})
          .code(),
      "");
  EXPECT_EQ(Said(kPerson), Lines{"picture"}) << "the page has not changed";
  EXPECT_EQ(Do(ann, "pictures.change", {{"subscription", id}, {"max_width", 0}})
                .code(),
            "bad-parameters");
  EXPECT_EQ(Do(ann, "pictures.change", {{"subscription", 99}}).code(),
            "unknown-subscription");
}

TEST_F(LiveTabsTest, ForgetsAClient) {
  OpenTab();
  GoTo("A page");
  Watch(Client(kPerson));
  live_->Forget(kPerson);
  DrawLater();
  EXPECT_EQ(Said(kPerson), Lines{});
  // One that leaves before its subscription is there.
  live_->Handle(Client(kPerson), "pictures.subscribe", {{"tab", tab_}}, {});
  live_->Forget(kPerson);
  Run();
  EXPECT_EQ(Said(kPerson), Lines{});
}

TEST_F(LiveTabsTest, KeepsTheSessionInUse) {
  OpenTab();
  const LiveClient ann = Client(kPerson);
  const uint64_t id = Watch(ann);
  const auto unused = [this] {
    return Ask("session.list").value()["sessions"][0]["unused_seconds"];
  };
  Pass(std::chrono::seconds(100));
  EXPECT_EQ(unused(), 0);
  Do(ann, "pictures.unsubscribe", {{"subscription", id}});
  Pass(std::chrono::seconds(100));
  EXPECT_EQ(unused(), 100);
}

// The whole way, with real threads and sockets.
class LiveServerTest : public testing::Test {
 protected:
  LiveServerTest() {
    On([this] {
      services_.manager->OpenSession(
          {}, [this](const OpenSessionResult& opened) {
            services_.manager->OpenTab(
                opened.session, {},
                [this](const OpenTabResult& tab) { tab_.set_value(tab.tab); });
            On([this] { Events().OnViewReady(1); });
          });
      On([this] {
        Events().OnPrepared({}, {});
        Events().OnStateChanged("ACTIVE");
      });
    });
    registry_ = std::make_shared<CommandRegistry>(
        core_.queue(), events_, std::make_shared<SessionGuard>(services_));
    server_ = std::make_unique<ApiServer>(
        core_.queue(), registry_, events_,
        LiveTabs::Create(services_, *events_, background_.queue()),
        [](const Caller&) {}, [](const std::string&) {});
    ApiOptions options;
    options.websocket.emplace();
    EXPECT_EQ(server_->Start(options, {runtime_.path()}), std::nullopt);
  }
  ~LiveServerTest() override {
    server_.reset();
    background_.Stop();
    core_.Stop();
  }

  void On(std::function<void()> task) { core_.queue()->Post(std::move(task)); }
  EngineSessionEvents& Events() { return *engine_->sessions.at(0)->events(); }

  void Draw() {
    PictureInfo info;
    info.sequence = ++sequence_;
    info.width = 64;
    info.height = 32;
    info.stride = 256;
    engine_->sessions.at(0)->streams.at(0)->OnPicture(
        info, [](uint8_t* pixels, size_t size) {
          std::fill_n(pixels, size, uint8_t{0x40});
          return true;
        });
  }

  void Play() {
    SoundInfo info;
    info.time_us = 10'000 * ++pieces_;
    info.rate = 48000;
    info.channels = 1;
    info.frames = 480;
    engine_->sessions.at(0)->streams.at(0)->OnSound(
        info, [](std::vector<float>& samples) {
          std::fill(samples.begin(), samples.end(), 1.0F);
          return true;
        });
  }

  const TemporaryDirectory runtime_;
  CoreThread core_;
  CoreThread background_;
  const std::shared_ptr<FakeEngine> engine_ = std::make_shared<FakeEngine>();
  const SessionServices services_ = MakeSessionServices(
      core_.queue(),
      core_.queue(),
      std::make_shared<SessionManager>(core_.queue(), engine_));
  const std::shared_ptr<EventBus> events_ =
      std::make_shared<EventBus>(core_.queue());
  std::shared_ptr<CommandRegistry> registry_;
  std::unique_ptr<ApiServer> server_;
  uint64_t pieces_ = 0;
  std::promise<std::string> tab_;
  uint64_t sequence_ = 0;
};

TEST_F(LiveServerTest, KeepsTheOrderOfCommandsAndInput) {
  RegisterHelpCommands(*registry_, services_);
  const std::string tab = tab_.get_future().get();
  UnixTestClient client(runtime_.path() / "t1000/api.sock");
  client.SayHello("ann", "person");
  const auto request = [](int id, const char* method, const Json& parameters) {
    return Json{{"id", id}, {"method", method}, {"params", parameters}};
  };
  const Json watch =
      client.Ask(request(1, "pictures.subscribe", {{"tab", tab}}));
  const Json id = watch["result"]["subscription"];
  ASSERT_TRUE(id.is_number()) << watch;
  std::promise<std::string> found;
  On([&] { found.set_value(services_.manager->SessionOf(tab)); });
  const std::string session = found.get_future().get();
  client.Ask(request(4, "control.take", {{"session", session}}));
  // Both are there before the core gets to the first one.
  std::promise<void> go_on;
  On([waits = go_on.get_future().share()] { waits.wait(); });
  client.Send(request(2, "blindfold.on", {{"session", session}}));
  client.Send({{"method", "input.paste"},
               {"params", {{"subscription", id}, {"text", "hunter2"}}}});
  client.Send(request(3, "events.subscribe",
                      {{"prefixes", Json::array({"nothing."})}}));
  // The connection answers this one itself.
  EXPECT_EQ(client.Read().value_or(Json())["id"], 3);
  go_on.set_value();
  const Json turned_on = client.Read().value_or(Json());
  EXPECT_EQ(turned_on["id"], 2) << turned_on;
  EXPECT_TRUE(turned_on.contains("result")) << turned_on;
  // A paste from before the blindfold would have been refused.
  std::promise<ClipboardContents> clipboard;
  On([&] {
    services_.manager->GetFiles(
        session, [&](const std::shared_ptr<SessionFiles>& files) {
          clipboard.set_value(*files->ReadClipboard(kPerson).contents);
        });
  });
  EXPECT_EQ(clipboard.get_future().get().formats["text/plain"], "hunter2");
}

TEST_F(LiveServerTest, SendsFilesOnTheUnixSocket) {
  const std::string tab = tab_.get_future().get();
  UnixTestClient client(runtime_.path() / "t1000/api.sock");
  client.SayHello("ann", "person");
  EXPECT_EQ(client.Ask({{"id", 1},
                        {"method", "pictures.subscribe"},
                        {"params", {{"tab", tab}}}})["result"]["format"],
            "bgra");
  Draw();
  EXPECT_EQ(client.Read().value_or(Json())["method"], "pictures.resized");
  for (int number = 1; number <= 6; ++number) {
    const Json message = client.Read().value_or(Json());
    EXPECT_EQ(message["method"], "picture");
    EXPECT_EQ(message["params"]["picture"], number);
    const UniqueFd file = client.TakeFile();
    std::string pixels(64 * 32 * 4, 'x');
    EXPECT_EQ(pread(file.get(), pixels.data(), pixels.size(), 0),
              ssize_t(pixels.size()));
    EXPECT_EQ(pixels, std::string(pixels.size(), '\x40'));
    client.Send({{"method", "pictures.release"},
                 {"params", {{"subscription", 1}, {"picture", number}}}});
    client.Send(
        {{"method", "pictures.next"}, {"params", {{"subscription", 1}}}});
    Draw();
  }
}

TEST_F(LiveServerTest, SendsBinaryFramesOnTheWebSocket) {
  const std::string tab = tab_.get_future().get();
  const auto access = ParseJson([this] {
    std::ostringstream text;
    text << std::ifstream(runtime_.path() / "t1000/api.json").rdbuf();
    return text.str();
  }());
  WebTestClient client(
      (*access)["url"],
      {{"Authorization", "Bearer " + (*access)["token"].get<std::string>()}});
  client.Ask(
      {{"id", 0},
       {"method", "hello"},
       {"params", {{"versions", {0}}, {"name", "ann"}, {"kind", "person"}}}});
  EXPECT_EQ(client.Ask({{"id", 1},
                        {"method", "pictures.subscribe"},
                        {"params", {{"tab", tab}}}})["result"]["format"],
            "jpeg");
  Draw();
  EXPECT_EQ(client.Read().value_or(Json())["method"], "pictures.resized");
  EXPECT_NE(client.ReadBinary().find("\"picture\":1"), std::string::npos);
  // Text again after it.
  EXPECT_EQ(client.Ask({{"id", 2},
                        {"method", "pictures.next"},
                        {"params", {{"subscription", 1}}}})["result"],
            Json::object());
  Draw();
  EXPECT_NE(client.ReadBinary().find("\"picture\":2"), std::string::npos);
}

TEST_F(LiveServerTest, SendsSoundOnBothSockets) {
  const std::string tab = tab_.get_future().get();
  const auto access = ParseJson([this] {
    std::ostringstream text;
    text << std::ifstream(runtime_.path() / "t1000/api.json").rdbuf();
    return text.str();
  }());
  UnixTestClient ann(runtime_.path() / "t1000/api.sock");
  WebTestClient bob(
      (*access)["url"],
      {{"Authorization", "Bearer " + (*access)["token"].get<std::string>()}});
  ann.SayHello("ann", "person");
  bob.Ask(
      {{"id", 0},
       {"method", "hello"},
       {"params", {{"versions", {0}}, {"name", "bob"}, {"kind", "person"}}}});
  const Json subscribe = {
      {"id", 1}, {"method", "sound.subscribe"}, {"params", {{"tab", tab}}}};
  EXPECT_EQ(ann.Ask(subscribe)["result"], Json({{"subscription", 1}}));
  EXPECT_EQ(bob.Ask(subscribe)["result"], Json({{"subscription", 2}}));
  // More than may wait, so this also shows that T1000 learns what has left.
  for (int number = 1; number <= 100; ++number) {
    Play();
    const Json message = ann.Read().value_or(Json());
    ASSERT_EQ(message["method"], "sound");
    const Json& sound = message["params"];
    EXPECT_EQ(sound["sound"], number);
    EXPECT_EQ(sound["missing"], 0);
    EXPECT_EQ(sound.value("samples", "").size(), 1280U);
  }
  // Some of them came together, as many as were there in time.
  int frames = 0;
  int messages = 0;
  while (frames < 100 * 480) {
    const std::string frame = bob.ReadBinary();
    ASSERT_GT(frame.size(), 4U);
    const size_t end = frame.find('}') + 1;
    const Json sound = ParseJson(frame.substr(4, end - 4)).value_or(Json());
    ASSERT_EQ(sound.value("sound", 0), ++messages);
    EXPECT_EQ(sound["missing"], 0);
    EXPECT_EQ(sound["time_us"], 10'000 + frames / 480 * 10'000);
    const int length = sound["frames"];
    EXPECT_EQ(frame.size(), end + 2 * length);
    EXPECT_TRUE(frame.ends_with("\xff\x7f"));
    frames += length;
  }
  EXPECT_EQ(frames, 100 * 480);
  EXPECT_LT(messages, 100);
}

}  // namespace
}  // namespace t1000
