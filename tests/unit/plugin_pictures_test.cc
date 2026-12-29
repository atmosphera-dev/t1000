// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// pictures.h and sound.h as plugins use them, in C and through the C++ wrapper:
// with real threads and an engine that the test plays.
#include "t1000/pictures.h"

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

#include "commands/session_guard.h"
#include "commands/session_services.h"
#include "fake_engine.h"
#include "journal.h"
#include "plugins/host.h"
#include "plugins/tab_pictures.h"
#include "scripted_plugin.h"
#include "t1000/page_log.hpp"
#include "t1000/pictures.hpp"
#include "t1000/sound.hpp"

namespace t1000 {
namespace {

std::string NameOf(int32_t kind) {
  switch (kind) {
    case T1000_PICTURE_NEW:
      return "new";
    case T1000_PICTURE_RESIZED:
      return "resized";
    case T1000_PICTURE_HIDDEN:
      return "hidden";
    case T1000_PICTURE_SHOWN:
      return "shown";
    case T1000_PICTURE_ENDED:
      return "ended";
  }
  return "unknown";
}

class PluginPicturesTest : public testing::Test {
 protected:
  void SetUp() override {
    ScriptedEntry<1>::plugin = &plugin_;
    plugin_.start = [this] {
      plugin_.Subscribe("call.started");
      const char* const schema =
          R"({"type":"object","properties":{"tab":{"type":"string"}},)"
          R"("additionalProperties":false})";
      EXPECT_EQ(
          plugin_.Register("one.see", schema, T1000_FOR_AGENTS, T1000_PAGE_SEE),
          T1000_OK);
      EXPECT_EQ(plugin_.Register("one.no", schema, T1000_FOR_AGENTS, 3),
                T1000_E_INVALID);
      return T1000_OK;
    };
    plugin_.on_command = [this](uint64_t call, const std::string&,
                                const std::string&) {
      plugin_.Reply(call, "{}");
    };
    plugin_.stop = [this] { journal_.Add("stop"); };
    ASSERT_EQ(host_.Start({{"/one.so", &ScriptedEntry<1>::kEntry, Json()}}),
              std::nullopt);
    pictures_ = static_cast<const t1000_pictures_api*>(
        plugin_.api->get_api(plugin_.host, Borrow(T1000_PICTURES)));
    ASSERT_TRUE(pictures_);
    std::promise<std::string> session;
    services_.manager->OpenSession({}, [&](const OpenSessionResult& result) {
      session.set_value(result.session);
    });
    OnCore([this] { Events().OnPrepared({}, {}); });
    OnCore([this] { Events().OnStateChanged("ACTIVE"); });
    session_ = session.get_future().get();
    std::promise<std::string> tab;
    services_.manager->OpenTab(session_, {}, [&](const OpenTabResult& result) {
      tab.set_value(result.tab);
    });
    OnCore([this] { Events().OnViewReady(engine_->sessions[0]->views[0]); });
    tab_ = tab.get_future().get();
  }

  ~PluginPicturesTest() override {
    host_.Stop();
    core_.Stop();
  }

  EngineSessionEvents& Events() { return *engine_->sessions[0]->events(); }

  // Returns when it has run, and what it has posted as well.
  void OnCore(std::function<void()> action) {
    core_.queue()->Post(std::move(action));
    for (int i = 0; i < 3; ++i) {
      std::promise<void> done;
      core_.queue()->Post([&done] { done.set_value(); });
      done.get_future().wait();
    }
  }

  void Show(uint8_t color) {
    PictureInfo info;
    info.document = 1;
    info.sequence = ++sequence_;
    info.width = 3;
    info.height = 2;
    info.stride = 16;
    info.scale = 2;
    engine_->sessions[0]->streams[0]->OnPicture(
        info, [color](uint8_t* pixels, size_t size) {
          std::fill_n(pixels, size, color);
          return true;
        });
  }

  t1000_status Follow(const std::string& tab, uint64_t* follower) {
    return pictures_->follow(
        plugin_.host, Borrow(tab),
        [](void* user_data, const t1000_picture_notice* notice) {
          static_cast<PluginPicturesTest*>(user_data)->journal_.Add(
              NameOf(notice->kind));
        },
        this, follower);
  }

  const t1000_picture* Take(uint64_t follower) {
    return pictures_->take(plugin_.host, follower);
  }

  Journal journal_;
  ScriptedPlugin plugin_;
  CoreThread core_;
  const std::shared_ptr<FakeEngine> engine_ = std::make_shared<FakeEngine>();
  const SessionServices services_ = MakeSessionServices(
      core_.queue(),
      core_.queue(),
      std::make_shared<SessionManager>(core_.queue(), engine_));
  const std::shared_ptr<EventBus> events_ =
      std::make_shared<EventBus>(core_.queue());
  const std::shared_ptr<CommandRegistry> registry_ =
      std::make_shared<CommandRegistry>(
          core_.queue(),
          events_,
          std::make_shared<SessionGuard>(services_));
  PluginHost host_{core_.queue(), registry_, events_, [](const std::string&) {},
                   MakePictureSource(services_)};
  const t1000_pictures_api* pictures_ = nullptr;
  uint64_t sequence_ = 0;
  std::string session_;
  std::string tab_;
};

TEST_F(PluginPicturesTest, GivesPicturesWithoutCopyingThem) {
  EXPECT_EQ(pictures_->struct_size, sizeof(t1000_pictures_api));
  uint64_t follower = 0;
  ASSERT_EQ(Follow(tab_, &follower), T1000_OK);
  Show(7);
  EXPECT_TRUE(journal_.WaitFor("new"));
  const t1000_picture* const picture = Take(follower);
  ASSERT_TRUE(picture);
  EXPECT_EQ(picture->page.width, 3);
  EXPECT_EQ(picture->page.height, 2);
  EXPECT_EQ(picture->page.stride, 16U);
  EXPECT_EQ(picture->scale, 2);
  EXPECT_FALSE(picture->list.data);
  std::promise<const uint8_t*> kept;
  services_.manager->LatestPicture(tab_, {}, [&](const PictureResult& latest) {
    kept.set_value(latest.picture.page->pixels());
  });
  EXPECT_EQ(picture->page.data, kept.get_future().get());
  EXPECT_FALSE(Take(follower));
  // It is there as long as the plugin holds it.
  Show(8);
  OnCore([this] { Events().OnViewClosed(1, "closed"); });
  EXPECT_TRUE(journal_.WaitFor("ended"));
  EXPECT_EQ(picture->page.data[31], 7);
  pictures_->release(plugin_.host, picture);
  pictures_->release(plugin_.host, nullptr);
}

TEST_F(PluginPicturesTest, GivesSound) {
  const auto sounds = plugin::Sounds::Of({plugin_.host, plugin_.api});
  ASSERT_TRUE(sounds);
  const auto clock = std::make_shared<SessionClock>();
  clock->Set(1000, 0);
  const auto play = [&](uint64_t time_us) {
    SoundInfo info{time_us, clock, 48000, 2, 3};
    engine_->sessions[0]->streams[0]->OnSound(info,
                                              [](std::vector<float>& samples) {
                                                samples = {1, 2, 3, 4, 5, 6};
                                                return true;
                                              });
    OnCore([] {});
  };
  std::promise<void> go_on;
  const std::shared_future<void> wait = go_on.get_future().share();
  uint64_t listener = 0;
  ASSERT_EQ(sounds->Listen(
                tab_,
                [&](const t1000_sound* sound) {
                  std::string line = "end";
                  if (sound) {
                    line = std::to_string(sound->time_us) + " " +
                           std::to_string(sound->rate);
                    for (int i = 0; i < sound->channels * sound->frames; ++i) {
                      line += " " + std::to_string(int(sound->samples[i]));
                    }
                  }
                  journal_.Add(line);
                  wait.wait();
                },
                &listener),
            T1000_OK);
  OnCore([] {});
  play(1005);
  EXPECT_TRUE(journal_.WaitFor("5 48000 1 2 3 4 5 6"));
  // The plugin is busy now, and gets no more than the next 100.
  for (uint64_t i = 0; i < 120; ++i) {
    play(2000 + i);
  }
  go_on.set_value();
  EXPECT_TRUE(journal_.WaitFor("1099 48000 1 2 3 4 5 6"));
  play(5000);
  EXPECT_TRUE(journal_.WaitFor("4000 48000 1 2 3 4 5 6"));
  sounds->Unlisten(listener);
  sounds->Unlisten(listener);
  EXPECT_TRUE(journal_.WaitFor("end"));
  EXPECT_EQ(journal_.Lines().size(), 103U);
  sounds->Unlisten(listener);
  uint64_t second = 0;
  EXPECT_EQ(
      sounds->Listen(
          tab_, [&](const t1000_sound*) { journal_.Add("last"); }, &second),
      T1000_OK);
  EXPECT_NE(second, listener);
  host_.Stop();
  EXPECT_EQ(journal_.Lines().back(), "stop");
  EXPECT_TRUE(journal_.WaitFor("last"));
  EXPECT_EQ(sounds->Listen(
                tab_, [](const t1000_sound*) {}, &second),
            T1000_E_NOT_RUNNING);
}

// What the core still does for a plugin that did not start comes after its end.
TEST_F(PluginPicturesTest, APluginThatFailsToStartMayGoAtOnce) {
  ScriptedPlugin broken;
  ScriptedEntry<2>::plugin = &broken;
  std::atomic<int> told = 0;
  broken.start = [&] {
    // Not through the C++ wrapper: that waits for the last call to free what it
    // needs, which never comes.
    const auto api = [&](const char* name) {
      return broken.api->get_api(broken.host, Borrow(name));
    };
    uint64_t follower = 0;
    EXPECT_EQ(static_cast<const t1000_pictures_api*>(api(T1000_PICTURES))
                  ->follow(
                      broken.host, Borrow(tab_),
                      [](void* user_data, const t1000_picture_notice*) {
                        ++*static_cast<std::atomic<int>*>(user_data);
                      },
                      &told, &follower),
              T1000_OK);
    EXPECT_EQ(static_cast<const t1000_sound_api*>(api(T1000_SOUND))
                  ->listen(
                      broken.host, Borrow(tab_),
                      [](void* user_data, const t1000_sound*) {
                        ++*static_cast<std::atomic<int>*>(user_data);
                      },
                      &told, &follower),
              T1000_OK);
    EXPECT_EQ(static_cast<const t1000_page_log_api*>(api(T1000_PAGE_LOG))
                  ->follow(
                      broken.host, Borrow(tab_),
                      [](void* user_data, t1000_string) {
                        ++*static_cast<std::atomic<int>*>(user_data);
                      },
                      &told, &follower),
              T1000_OK);
    return T1000_E_FAILED;
  };
  // Nothing of that is done before the plugin has gone.
  std::promise<void> gone;
  core_.queue()->Post([wait = gone.get_future().share()] { wait.wait(); });
  EXPECT_NE(Plugin(
                ScriptedEntry<2>::kEntry, "{}", registry_,
                [](const std::string&) {}, MakePictureSource(services_))
                .Start(),
            std::nullopt);
  gone.set_value();
  OnCore([] {});
  EXPECT_EQ(told, 0);
}

TEST_F(PluginPicturesTest, GivesThePageLog) {
  const auto logs = plugin::PageLogs::Of({plugin_.host, plugin_.api});
  ASSERT_TRUE(logs);
  FakeEngineSession& tab = *engine_->sessions[0];
  tab.refuses_tools = false;
  const auto say = [&](const std::string& text) {
    tab.tools.at(1).back()->OnToolsMessage(
        ToText({{"method", "Runtime.consoleAPICalled"},
                {"params",
                 {{"type", "error"},
                  {"timestamp", 1000},
                  {"args", {{{"type", "string"}, {"value", text}}}}}}}));
  };
  std::promise<void> go_on;
  const std::shared_future<void> wait = go_on.get_future().share();
  uint64_t follower = 0;
  ASSERT_EQ(logs->Follow(
                tab_,
                [&](std::optional<std::string_view> json) {
                  std::string line = "end";
                  if (json) {
                    line.clear();
                    const Json log = Json::parse(*json);
                    for (const Json& each : log.at("messages")) {
                      line += each["text"].get<std::string>() + " ";
                      EXPECT_EQ(each["level"], "error");
                      EXPECT_TRUE(each["time_us"].is_number_integer());
                    }
                  }
                  journal_.Add(line);
                  wait.wait();
                },
                &follower),
            T1000_OK);
  OnCore([] {});  // Until the tools have been asked.
  OnCore([&] {
    for (const std::string& asked : std::vector(tab.tools_commands.at(1))) {
      tab.tools.at(1).back()->OnToolsMessage(ToText(
          {{"id", Json::parse(asked)["id"]}, {"result", Json::object()}}));
    }
  });
  say("one");
  EXPECT_TRUE(journal_.WaitFor("one "));
  // The plugin is busy now, so all of this waits.
  say("two");
  std::this_thread::sleep_for(2 * LogFollower::kGather);
  say("three");
  OnCore([] {});
  go_on.set_value();
  EXPECT_TRUE(journal_.WaitFor("two three "));
  logs->Unfollow(follower);
  EXPECT_TRUE(journal_.WaitFor("end"));
  logs->Unfollow(follower);
  uint64_t second = 0;
  EXPECT_EQ(logs->Follow(
                "t-none", [&](const auto&) { journal_.Add("none"); }, &second),
            T1000_OK);
  EXPECT_TRUE(journal_.WaitFor("none"));
  EXPECT_NE(second, follower);
  const auto* const api = static_cast<const t1000_page_log_api*>(
      plugin_.api->get_api(plugin_.host, Borrow(T1000_PAGE_LOG)));
  EXPECT_EQ(api->follow(plugin_.host, Borrow(tab_), nullptr, nullptr, &second),
            T1000_E_INVALID);
  EXPECT_EQ(logs->Follow(
                tab_, [&](const auto&) { journal_.Add("last"); }, &second),
            T1000_OK);
  host_.Stop();
  EXPECT_EQ(journal_.Lines().back(), "stop");
  EXPECT_TRUE(journal_.WaitFor("last"));
  EXPECT_EQ(
      logs->Follow(tab_, [](const auto&) {}, &second), T1000_E_NOT_RUNNING);
}

TEST_F(PluginPicturesTest, SaysWhereTheListIs) {
  uint64_t follower = 0;
  ASSERT_EQ(Follow(tab_, &follower), T1000_OK);
  Show(1);
  const auto stream = engine_->sessions[0]->streams[0];
  stream->OnDropDown(ViewRect{5, -1, 1, 1});
  PictureInfo info;
  info.surface = Surface::kDropDown;
  info.sequence = 1;
  info.width = info.height = 2;
  info.stride = 8;
  stream->OnPicture(info, [](uint8_t* pixels, size_t size) {
    std::fill_n(pixels, size, uint8_t{9});
    return true;
  });
  OnCore([] {});
  const t1000_picture* const picture = Take(follower);
  ASSERT_TRUE(picture && picture->list.data);
  EXPECT_EQ(picture->list.data[0], 9);
  EXPECT_EQ(picture->list.width, 2);
  EXPECT_EQ(picture->list_x, 10);
  EXPECT_EQ(picture->list_y, -2);
  pictures_->release(plugin_.host, picture);
}

TEST_F(PluginPicturesTest, TellsOfBlindfoldsAndEnds) {
  uint64_t follower = 0;
  ASSERT_EQ(Follow(tab_, &follower), T1000_OK);
  const Caller agent{"claude", CallerKind::kAgent};
  OnCore([&] { services_.sharing->TurnBlindfoldOn(agent, session_); });
  EXPECT_TRUE(journal_.WaitFor("hidden"));
  Show(1);
  OnCore([] {});
  EXPECT_FALSE(Take(follower));
  OnCore([&] { services_.sharing->TurnBlindfoldOff(agent, session_); });
  EXPECT_TRUE(journal_.WaitFor("shown"));
  pictures_->unfollow(plugin_.host, follower);
  EXPECT_TRUE(journal_.WaitFor("ended"));
  pictures_->unfollow(plugin_.host, follower);
  pictures_->unfollow(plugin_.host, 99);
  EXPECT_FALSE(Take(follower));
  uint64_t nobody = 0;
  ASSERT_EQ(Follow("t-none", &nobody), T1000_OK);
  EXPECT_NE(nobody, follower);
  OnCore([] {});
}

TEST_F(PluginPicturesTest, CommandsOfPluginsRespectTheBlindfold) {
  std::promise<Json> event;
  plugin_.on_event = [&](const std::string&, const std::string& json) {
    event.set_value(Json::parse(json));
  };
  const Caller agent{"claude", CallerKind::kAgent};
  const auto see = [&] {
    std::promise<std::string> code;
    registry_->Call("mcp", agent, "one.see", {{"tab", tab_}},
                    [&](const CommandResult& result) {
                      code.set_value(result.error ? result.error->code : "");
                    });
    return code.get_future().get();
  };
  EXPECT_EQ(see(), "");
  const Json started = event.get_future().get();
  EXPECT_EQ(started["session"], session_);
  EXPECT_EQ(started["page_use"], "see");
  EXPECT_EQ(started["parameters"], Json({{"tab", tab_}}));
  event = {};
  OnCore([&] { services_.sharing->TurnBlindfoldOn(agent, session_); });
  EXPECT_EQ(see(), "blindfolded");
  EXPECT_EQ(event.get_future().get()["hidden"], true);
}

TEST_F(PluginPicturesTest, EndsBeforeThePluginStops) {
  uint64_t follower = 0;
  ASSERT_EQ(Follow(tab_, &follower), T1000_OK);
  Show(5);
  EXPECT_TRUE(journal_.WaitFor("new"));
  const t1000_picture* const picture = Take(follower);
  host_.Stop();
  EXPECT_EQ(journal_.Lines(),
            (std::vector<std::string>{"resized", "new", "ended", "stop"}));
  EXPECT_EQ(Follow(tab_, &follower), T1000_E_NOT_RUNNING);
  EXPECT_FALSE(Take(follower));
  EXPECT_EQ(picture->page.data[0], 5);
  pictures_->release(plugin_.host, picture);
}

TEST_F(PluginPicturesTest, NobodyFollowsForAPluginThatDoesNotStart) {
  const auto source = MakePictureSource(services_);
  ScriptedPlugin failing;
  ScriptedEntry<2>::plugin = &failing;
  failing.start = [&] {
    const auto* const sounds = static_cast<const t1000_sound_api*>(
        failing.api->get_api(failing.host, Borrow(T1000_SOUND)));
    const auto* const pictures = static_cast<const t1000_pictures_api*>(
        failing.api->get_api(failing.host, Borrow(T1000_PICTURES)));
    uint64_t id = 0;
    EXPECT_EQ(sounds->listen(
                  failing.host, Borrow(tab_), [](void*, const t1000_sound*) {},
                  nullptr, &id),
              T1000_OK);
    EXPECT_EQ(pictures->follow(
                  failing.host, Borrow(tab_),
                  [](void*, const t1000_picture_notice*) {}, nullptr, &id),
              T1000_OK);
    OnCore([] {});
    EXPECT_EQ(source->follower_count(), 1U);
    return T1000_E_FAILED;
  };
  PluginHost host(
      core_.queue(), registry_, events_, [](const std::string&) {}, source);
  EXPECT_TRUE(host.Start({{"/two.so", &ScriptedEntry<2>::kEntry, Json()}}));
  OnCore([] {});
  EXPECT_EQ(source->follower_count(), 0U);
  engine_->sessions[0]->streams[0]->OnSound({1, nullptr, 48000, 1, 1},
                                            [](std::vector<float>&) {
                                              ADD_FAILURE() << "is heard";
                                              return false;
                                            });
  host.Stop();
}

TEST_F(PluginPicturesTest, RefusesWhatItCannotAnswer) {
  uint64_t follower = 0;
  EXPECT_EQ(
      pictures_->follow(plugin_.host, Borrow(tab_), nullptr, this, &follower),
      T1000_E_INVALID);
  EXPECT_EQ(Follow(tab_, nullptr), T1000_E_INVALID);
  EXPECT_FALSE(
      plugin_.api->get_api(plugin_.host, Borrow("t1000.pictures/999")));
}

TEST_F(PluginPicturesTest, WorksInCpp) {
  const plugin::Host host(plugin_.host, plugin_.api);
  const auto pictures = plugin::Pictures::Of(host);
  ASSERT_TRUE(pictures);
  auto freed = std::make_shared<int>(0);
  uint64_t follower = 0;
  ASSERT_EQ(pictures->Follow(
                tab_,
                [this, freed](const t1000_picture_notice& notice) {
                  journal_.Add("cpp " + NameOf(notice.kind));
                  throw 1;
                },
                &follower),
            T1000_OK);
  Show(3);
  EXPECT_TRUE(journal_.WaitFor("cpp new"));
  std::shared_ptr<const t1000_picture> picture = pictures->Take(follower);
  ASSERT_TRUE(picture);
  EXPECT_FALSE(pictures->Take(follower));
  EXPECT_EQ(picture->page.data[0], 3);
  picture.reset();
  EXPECT_GT(freed.use_count(), 1);
  pictures->Unfollow(follower);
  EXPECT_TRUE(journal_.WaitFor("cpp ended"));
  host_.Stop();
  EXPECT_EQ(freed.use_count(), 1);
  EXPECT_EQ(pictures->Follow(
                tab_, [freed](const t1000_picture_notice&) {}, &follower),
            T1000_E_NOT_RUNNING);
  EXPECT_EQ(freed.use_count(), 1);
}

}  // namespace
}  // namespace t1000
