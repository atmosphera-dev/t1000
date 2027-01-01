// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The plugin in T1000's core with all of its threads. The test plays the engine
// and an agent that calls commands.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "commands/session_guard.h"
#include "commands/session_services.h"
#include "fake_engine.h"
#include "files.h"
#include "journal.h"
#include "page_builder.h"
#include "plugins/host.h"
#include "plugins/tab_pictures.h"
#include "plugins/tab_sound.h"
#include "png.h"
#include "read_video.h"
#include "samples.h"
#include "serve/core_commands.h"
#include "step_log.h"
#include "store.h"
#include "worker.h"

namespace t1000 {
namespace {

using recorder::Difference;
using recorder::NowUs;
using recorder::ReadVideo;
using recorder::ReadVideoFile;

constexpr uint32_t kRed = 0xc02010;
constexpr uint32_t kGreen = 0x10a030;
constexpr uint32_t kBlue = 0x2030d0;
constexpr char kSecret[] = "correct-horse";
const Caller kAnn{"Ann", CallerKind::kPerson};

class RecorderPluginTest : public testing::Test {
 protected:
  void SetUp() override {
    RegisterCoreCommands(registry_, services_, events_);
    ASSERT_EQ(host_->Start({{"/recorder.so",
                             &t1000_plugin_entry,
                             {{"folder", folder_.path()}}}}),
              std::nullopt);
    events_->AddObserverForPeopleToo([this](const Event& event) {
      if (event.name == "popup.offered") {
        popup_ = event.data["popup"];
      }
    });
    clock_->Set(0, 0);
    session_ = OpenSession();
    tab_ = OpenTab();
  }

  void TearDown() override {
    host_.reset();
    core_.Stop();
    for (const std::string& line : log_.Lines()) {
      EXPECT_EQ(line.find("] error: "), std::string::npos) << line;
    }
  }

  // Runs on the core thread. Returns when it and what it has posted are done.
  void OnCore(std::function<void()> action) {
    core_.queue()->Post(std::move(action));
    for (int i = 0; i < 6; ++i) {
      std::promise<void> done;
      core_.queue()->Post([&done] { done.set_value(); });
      done.get_future().wait();
    }
  }

  using Pending = std::shared_ptr<std::promise<Json>>;

  Pending Begin(const std::string& command,
                const Json& parameters,
                const Caller& caller = {"claude", CallerKind::kAgent}) {
    auto answer = std::make_shared<std::promise<Json>>();
    registry_->Call(
        "mcp", caller, command, parameters,
        [answer](const CommandResult& result) {
          answer->set_value(result.error
                                ? Json{{"error", ErrorJson(*result.error)}}
                                : result.value);
        });
    OnCore([] {});
    return answer;
  }
  static Json Get(const Pending& pending) {
    return pending->get_future().get();
  }
  Json Call(const std::string& command, const Json& parameters) {
    return Get(Begin(command, parameters));
  }
  Json CallAsPerson(const std::string& command, const Json& parameters) {
    return Get(Begin(command, parameters, kAnn));
  }
  std::string CodeOf(const std::string& command, const Json& parameters) {
    const Json answer = Call(command, parameters);
    return answer.contains("error") ? answer["error"]["code"] : Json("");
  }

  EngineSessionEvents& Engine() { return *engine_->sessions.back()->events(); }

  std::string OpenSession() {
    const Pending opening = Begin("session.open", Json::object());
    OnCore([this] { Engine().OnPrepared({}, {}); });
    OnCore([this] { Engine().OnStateChanged("ACTIVE"); });
    return Get(opening)["session"];
  }
  std::string OpenTab() {
    const Pending opening = Begin("tab.open", {{"session", session_}});
    OnCore([this] {
      Engine().OnViewReady(engine_->sessions.back()->views.back());
    });
    return Get(opening)["tab"];
  }

  // As an agent does. The page draws one picture of this color.
  Json GoTo(const std::string& url, const std::string& title, uint32_t color) {
    const Pending going = Begin("tab.goto", {{"tab", tab_}, {"url", url}});
    OnCore([&] {
      ++document_;
      Engine().OnTitleChanged(1, document_, title);
      Engine().OnNavigationState(1, {url, false, false, false});
      Engine().OnNavigationComplete(1, ++request_, document_, 200);
    });
    Show(color);
    return Get(going);
  }

  FakeEngineSession& Page() { return *engine_->sessions.back(); }
  // The developer tools of the first tab.
  void Say(const std::string& method, const Json& parameters) {
    Page().tools.at(1).back()->OnToolsMessage(
        ToText({{"method", method}, {"params", parameters}}));
    OnCore([] {});
  }
  static double SystemMs() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
  }
  void SayError(const std::string& text) {
    Say("Runtime.consoleAPICalled",
        {{"type", "error"},
         {"timestamp", SystemMs()},
         {"args", {{{"type", "string"}, {"value", text}}}}});
  }
  void Request(const std::string& id, const std::string& url) {
    Say("Network.requestWillBeSent",
        {{"requestId", id},
         {"type", "XHR"},
         {"wallTime", SystemMs() / 1000},
         {"request",
          {{"url", url},
           {"method", "POST"},
           {"headers", {{"Authorization", "Basic abc"}}}}}});
  }
  // The tools have done all that they were asked for.
  void AnswerTools(EngineViewId view = 1) {
    const std::vector<std::string> asked = Page().tools_commands[view];
    for (const std::string& command : asked) {
      Page().tools.at(view).back()->OnToolsMessage(ToText(
          {{"id", Json::parse(command)["id"]}, {"result", Json::object()}}));
    }
    OnCore([] {});
  }
  // What the files have of the pages' log, for all steps.
  std::string Log(const std::string& recording) {
    std::string text;
    const auto history = recorder::Store(folder_.path()).Read(recording);
    for (const uint64_t step : history->StepsWithLog()) {
      text += std::to_string(step) + ": " +
              recorder::DescribeLog(history->ReadLog(step)) + "\n";
    }
    return text;
  }

  // The page closes its tab, like a window for signing in when it is done.
  void CloseTab(size_t view) {
    OnCore([this, view] {
      Engine().OnViewClosed(engine_->sessions.back()->views[view], "closed");
    });
  }

  enum class Side { kLeft, kRight };

  // The tab plays 20 ms of a tone, on one side only.
  void Play(int64_t time_us, size_t view = 0, Side side = Side::kLeft) {
    recorder::Sound beep = recorder::Beep(960);
    const auto right = beep.samples.begin() + 960;
    std::fill(side == Side::kLeft ? right : beep.samples.begin(),
              side == Side::kLeft ? beep.samples.end() : right, 0.0F);
    engine_->sessions.back()->streams[view]->OnSound(
        {static_cast<uint64_t>(time_us), clock_, 48000, 2, 960},
        [&beep](std::vector<float>& samples) {
          samples = beep.samples;
          return true;
        });
    OnCore([] {});
  }

  void Show(uint32_t color,
            int64_t time_us = NowUs(),
            int width = 64,
            size_t view = 0) {
    const recorder::Picture painted = recorder::Paint(color, width);
    PictureInfo info;
    info.document = document_;
    info.sequence = ++sequence_;
    info.capture_time_us = info.begin_time_us = static_cast<uint64_t>(time_us);
    info.clock = clock_;
    info.width = painted.width;
    info.height = painted.height;
    info.stride = static_cast<size_t>(painted.stride);
    engine_->sessions.back()->streams[view]->OnPicture(
        info, [&painted](uint8_t* pixels, size_t size) {
          std::copy_n(painted.pixels.get(), size, pixels);
          return true;
        });
    OnCore([] {});
  }

  // The recorder has got everything until now, and then more time passes than a
  // picture of the video lasts at least.
  void LetTimePass() {
    // It gets this behind all the rest.
    Call("recording.list", Json::object());
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
  }

  void Blindfold(bool on) {
    EXPECT_EQ(
        CodeOf(on ? "blindfold.on" : "blindfold.off", {{"session", session_}}),
        "");
  }

  // The browser has nothing more to tell from under the blindfold.
  // After a blindfold: the page describes itself, which stands still. Then what
  // it says is public again.
  void DescribePage() {
    Element root = Make(1, "rootWebArea", "", {});
    root.node.bounds = PageRect{0, 0, 64, 48};
    PageUpdate update = WholePage(++page_updates_, {MakeFrame("main", root)});
    update.document = document_;
    update.geometry = ++geometry_;
    update.clock = clock_;
    update.capture_time_us = static_cast<uint64_t>(NowUs());
    OnCore([&] {
      Engine().OnViewGeometry(1, geometry_);
      Engine().OnPageUpdate(1, update);
    });
  }
  void CatchUp() {
    for (int i = 0; i < 2; ++i) {
      OnCore([this] {
        for (const auto& [view, number] :
             std::exchange(engine_->sessions.at(0)->catch_ups, {})) {
          Engine().OnCaughtUp(view, number);
        }
      });
    }
  }

  std::string StartRecording(Json options = Json::object()) {
    options["session"] = session_;
    const Json started = Call("recording.start", options);
    EXPECT_TRUE(started.contains("recording")) << started;
    LetTimePass();
    return started.value("recording", "");
  }
  Json StopRecording() {
    LetTimePass();
    return Call("recording.stop", {{"session", session_}});
  }

  // The only recording there is.
  void WaitUntilFinished() {
    while (Call("recording.list", Json::object())["recordings"][0]["state"] !=
           "finished") {
      std::this_thread::yield();
    }
  }

  ReadVideo Video(const std::string& recording, int number = 1) {
    return ReadVideoFile(
        folder_ / (recording + "/video-" + std::to_string(number) + ".webm"));
  }

  // A letter for each picture that is not like the one before, and "-" for "Not
  // recorded".
  std::string Colors(const std::string& recording) {
    std::string colors;
    for (const recorder::ReadPicture& picture : Video(recording).pictures) {
      const char color = Shows(picture, kRed)       ? 'r'
                         : Shows(picture, kGreen)   ? 'g'
                         : Shows(picture, kBlue)    ? 'b'
                         : Shows(picture, 0x606060) ? '-'
                                                    : '?';
      if (colors.empty() || colors.back() != color) {
        colors += color;
      }
    }
    return colors;
  }

  // What the lines of the history are about, in their order.
  std::vector<std::string> History(const std::string& recording) {
    std::vector<std::string> kinds;
    const Json steps = Call("recording.steps", {{"recording", recording}});
    for (const Json& line : steps["steps"]) {
      kinds.push_back(line.value("command", line.value("kind", "")) +
                      (line.contains("withheld") ? " withheld" : "") +
                      (line.contains("unfinished") ? " unfinished" : ""));
    }
    return kinds;
  }

  // Whether |text| is in any file, or in the name of one.
  bool IsAnywhere(const std::string& text) {
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(folder_.path())) {
      if (entry.path().string().find(text) != std::string::npos) {
        return true;
      }
      if (entry.is_regular_file()) {
        const auto bytes = recorder::ReadFile(entry.path().parent_path(),
                                              entry.path().filename());
        if (!bytes || bytes->find(text) != std::string::npos) {
          return true;
        }
      }
    }
    return false;
  }

  static bool Shows(const recorder::ReadPicture& picture, uint32_t color) {
    return Difference(picture.ColorAt(9, 9), color) <= 8;
  }

  recorder::TemporaryFolder folder_;
  Journal log_;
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
  std::unique_ptr<PluginHost> host_ = std::make_unique<PluginHost>(
      core_.queue(),
      registry_,
      events_,
      [this](const std::string& line) { log_.Add(line); },
      MakePictureSource(services_));
  const std::shared_ptr<SessionClock> clock_ = std::make_shared<SessionClock>();
  std::string session_;
  std::string tab_;
  std::string popup_;  // The last one offered.
  uint64_t document_ = 0;
  uint64_t request_ = 0;
  uint64_t sequence_ = 0;
  uint64_t page_updates_ = 0;
  uint64_t geometry_ = 1;
};

TEST_F(RecorderPluginTest, RecordsWhatAnAgentDoes) {
  GoTo("http://a/", "Before", kRed);
  const std::string recording = StartRecording(
      {{"name", "Shopping"}, {"console", false}, {"network", false}});
  GoTo("http://b/", "Shop", kGreen);
  EXPECT_EQ(CodeOf("tab.goto", {{"tab", "t-none"}, {"url", "x"}}),
            "unknown-tab");
  EXPECT_EQ(CodeOf("page.act", {{"tab", tab_}, {"ref", "e9"}}),
            "bad-parameters");

  // While it runs. What the recorder is asked for is no step.
  const Json steps =
      Call("recording.steps", {{"recording", recording}, {"text", "shop"}});
  ASSERT_LE(steps["steps"].size(), 1U);

  const Json ended = StopRecording();
  EXPECT_EQ(ended["recording"], recording);
  EXPECT_EQ(ended["steps"], 2);
  EXPECT_EQ(ended["video"], Json::array({"video-1.webm"}));
  EXPECT_FALSE(ended.contains("problems"));
  EXPECT_NE(recording.find("Shopping"), std::string::npos);

  const Json all = Call("recording.steps", {{"recording", recording}});
  Json first;
  for (const Json& line : all["steps"]) {
    if (line.value("step", 0) == 1) {
      first = line;
    }
  }
  EXPECT_EQ(first["command"], "tab.goto");
  EXPECT_EQ(first["params"], (Json{{"tab", tab_}, {"url", "http://b/"}}));
  EXPECT_EQ(first["caller"]["label"], "claude");
  EXPECT_EQ(first["page"], (Json{{"url", "http://b/"}, {"title", "Shop"}}));
  EXPECT_EQ(first["pictures"], Json::array({"before", "after"}));
  EXPECT_FALSE(first.contains("result"));
  const Json failed =
      Call("recording.steps", {{"recording", recording}, {"errors", true}});
  ASSERT_EQ(failed["steps"].size(), 1U);
  EXPECT_EQ(failed["steps"][0]["error"]["code"], "bad-parameters");

  const Json one =
      Call("recording.step", {{"recording", recording}, {"step", 1}});
  EXPECT_EQ(one["result"]["title"], "Shop");
  const auto picture = [&](const char* when) {
    return Call("recording.picture",
                {{"recording", recording}, {"step", 1}, {"when", when}});
  };
  EXPECT_EQ(picture("before")["image"]["mime"], "image/png");
  EXPECT_NE(picture("before"), picture("after"));
  EXPECT_EQ(Call("recording.picture", {{"recording", recording}, {"step", 1}}),
            picture("after"));
  const Json compared =
      Call("recording.compare",
           {{"recording", recording}, {"first", 1}, {"second", 2}});
  EXPECT_NE(compared["text"].get<std::string>().find("-title: Shop"),
            std::string::npos)
      << compared;

  const ReadVideo video = Video(recording);
  ASSERT_GE(video.pictures.size(), 3U);
  EXPECT_TRUE(Shows(video.pictures[0], kRed));
  EXPECT_TRUE(Shows(video.pictures.back(), kGreen));

  EXPECT_EQ(Call("recording.list", Json::object())["recordings"][0]["state"],
            "finished");
  EXPECT_EQ(CodeOf("recording.delete", {{"recording", recording}}), "");
  EXPECT_TRUE(std::filesystem::is_empty(folder_.path()));
}

// The one rule that has no exception.
TEST_F(RecorderPluginTest, NothingOfABlindfoldedTimeReachesAFile) {
  GoTo("http://a/", "Shop", kRed);
  const std::string recording =
      StartRecording({{"console", false}, {"network", false}});
  // Ends under the blindfold.
  const Pending early =
      Begin("tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  Blindfold(true);
  OnCore([this] {
    Engine().OnTitleChanged(1, ++document_, kSecret);
    Engine().OnNavigationComplete(1, ++request_, document_, 200);
  });
  EXPECT_EQ(Get(early).value("title", ""), "");
  EXPECT_EQ(GoTo("http://bank/" + std::string(kSecret), kSecret, kBlue)
                .value("title", ""),
            "");
  CodeOf("page.type", {{"tab", tab_}, {"text", kSecret}});
  CodeOf("page.read", {{"tab", tab_}});
  CodeOf("no.such", {{"tab", tab_}, {"text", kSecret}});
  CodeOf("help.ask",
         {{"session", session_}, {"reason", kSecret}, {"seconds", 0}});
  CodeOf("help.withdraw", {{"session", session_}});
  // A step that starts under the blindfold and ends after it.
  const Pending late = Begin(
      "tab.goto", {{"tab", tab_}, {"url", std::string("http://") + kSecret}});
  const int64_t hidden_us = NowUs();
  Show(kBlue, hidden_us);
  LetTimePass();
  Blindfold(false);
  // Drawn under it, but it arrives only now.
  Show(kBlue, hidden_us + 1);
  OnCore([this] {
    Engine().OnTitleChanged(1, ++document_, kSecret);
    Engine().OnNavigationComplete(1, ++request_, document_, 200);
  });
  Get(late);
  EXPECT_FALSE(IsAnywhere(kSecret));
  LetTimePass();
  Show(kGreen);
  CatchUp();
  GoTo("http://c/", "Shop again", kGreen);
  const Json ended = StopRecording();
  EXPECT_FALSE(ended.contains("problems")) << ended;

  EXPECT_FALSE(IsAnywhere(kSecret));
  EXPECT_TRUE(IsAnywhere("Shop again"));
  // Also not again what the page showed before the blindfold.
  EXPECT_EQ(Colors(recording), "r-g");
  EXPECT_EQ(History(recording),
            (std::vector<std::string>{"paused", "blindfold.on withheld",
                                      "tab.goto withheld", "resumed", "event",
                                      "tab.goto"}));
  const auto blue = EncodePng(recorder::Paint(kBlue));
  EXPECT_FALSE(IsAnywhere(recorder::Hash(*blue)));
}

TEST_F(RecorderPluginTest, RecordsWhatPagesSayAndLoad) {
  Page().refuses_tools = false;
  const std::string recording = StartRecording();
  AnswerTools();
  GoTo("http://a/", "Shop", kRed);
  SayError("Out of tea");
  Request("1", "http://a/buy");
  Say("Network.responseReceived",
      {{"requestId", "1"}, {"response", {{"status", 500}}}});
  Say("Network.loadingFinished",
      {{"requestId", "1"}, {"encodedDataLength", 74}});
  CodeOf("tab.resize", {{"tab", tab_}, {"width", -1}, {"height", 1}});
  Blindfold(true);
  SayError(kSecret);
  Request("2", std::string("http://a/") + kSecret);
  LetTimePass();
  Blindfold(false);
  AnswerTools();
  Show(kGreen);
  DescribePage();
  CatchUp();
  AnswerTools();
  LetTimePass();
  // Right before the end.
  SayError("The last words");
  Call("recording.stop", {{"session", session_}});
  EXPECT_FALSE(IsAnywhere(kSecret));
  EXPECT_FALSE(IsAnywhere("Basic abc"));
  EXPECT_FALSE(IsAnywhere("listening")) << "it was heard all the time";
  const Json steps = Call("recording.steps", {{"recording", recording}});
  // Behind the event that the page has loaded.
  EXPECT_EQ(steps["steps"][1]["notes"], "1 error, 1 failed request") << steps;
  const Json step =
      Call("recording.step", {{"recording", recording}, {"step", 1}});
  EXPECT_EQ(step["console"][0]["text"], "Out of tea");
  EXPECT_EQ(step["requests"][0]["url"], "http://a/buy");
  EXPECT_EQ(step["requests"][0]["transferred"], 74);
  EXPECT_FALSE(step["requests"][0].contains("bytes"));
  const Json requests = Call("recording.search", {{"recording", recording},
                                                  {"what", "request"},
                                                  {"text", "buy"}})["found"];
  ASSERT_EQ(requests.size(), 1u);
  EXPECT_EQ(requests[0]["step"], 1);
  EXPECT_EQ(requests[0]["transferred"], 74);
  EXPECT_FALSE(requests[0].contains("bytes"));
  const Json found = Call("recording.search", {{"recording", recording},
                                               {"what", "console"},
                                               {"text", "last"},
                                               {"failed", true},
                                               {"first", 2}})["found"];
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(found[0]["step"], 3);
  // The second has failed, and the third is the blindfold.
  EXPECT_EQ(Log(recording), "1: 1 error, 1 failed request\n3: 1 error\n");

  // Without them, the browser is not even asked.
  Page().tools_commands.clear();
  OpenTab();
  const std::string without =
      StartRecording({{"console", false}, {"network", false}});
  SayError("Out of tea");
  StopRecording();
  EXPECT_EQ(Log(without), "");
  const std::string only_console = StartRecording({{"network", false}});
  AnswerTools(Page().views.back());
  SayError("Out of tea");
  Request("3", "http://a/x");
  StopRecording();
  EXPECT_EQ(Log(only_console), "0: 1 error\n");
  const auto history = recorder::Store(folder_.path()).Read(only_console);
  EXPECT_TRUE(history->ReadLog(0).requests.empty());
  EXPECT_FALSE(IsAnywhere("http://a/x"));

  const auto compare = [&](Json parameters) {
    parameters["recording"] = without;
    return Call("recording.compare", parameters);
  };
  const Json runs = compare({{"with", recording}});
  EXPECT_FALSE(runs["new"].contains("console"));
  EXPECT_EQ(runs["cannot_tell"]["console"].size(), 2u);
  EXPECT_EQ(runs["missing"][0], "First: It was recorded without the console.");
  for (const Json& bad : {Json::object(), Json{{"first", 1}},
                          Json{{"with", recording}, {"second", 1}}}) {
    EXPECT_EQ(compare(bad)["error"]["code"], "bad-parameters") << bad;
  }
  EXPECT_EQ(compare({{"with", "none"}})["error"]["code"], "unknown-recording");
  EXPECT_EQ(
      compare(
          {{"with", recording}, {"first", 1}, {"second", 9}})["error"]["code"],
      "unknown-step");
}

// A silent page is not the same as one that nobody hears.
TEST_F(RecorderPluginTest, SaysWhenItCouldNotHearAPage) {
  GoTo("http://a/", "Shop", kRed);
  const std::string refused = StartRecording();
  LetTimePass();
  LetTimePass();
  const Json ended = StopRecording();
  ASSERT_EQ(ended["problems"].size(), 1u) << ended;
  const std::string problem = ended["problems"][0];
  EXPECT_TRUE(problem.starts_with("T1000 did not hear tab " + tab_ + " from "))
      << problem;
  EXPECT_EQ(Call("recording.steps", {{"recording", refused}})["before"],
            "not listened to");

  // It listens, until a message is too long for the tools.
  Page().refuses_tools = false;
  const std::string recording = StartRecording();
  Say("Page.frameNavigated", {{"frame", {{"id", "F"}, {"loaderId", "L"}}}});
  AnswerTools();
  LetTimePass();
  LetTimePass();
  CodeOf("tab.resize", {{"tab", tab_}, {"width", -1}, {"height", 1}});
  // The last thing that it hears: from there on, something may be missing.
  SayError("Out of tea");
  Page().tools.at(1).back()->OnToolsClosed();
  OnCore([] {});
  LetTimePass();
  LetTimePass();
  CodeOf("tab.resize", {{"tab", tab_}, {"width", -1}, {"height", 1}});
  LetTimePass();
  EXPECT_EQ(StopRecording()["problems"].size(), 1u);
  const Json steps = Call("recording.steps", {{"recording", recording}});
  EXPECT_FALSE(steps.contains("before")) << steps;
  EXPECT_EQ(steps["steps"][0]["notes"], "1 error, not listened to") << steps;
  EXPECT_EQ(steps["steps"][1]["notes"], "not listened to") << steps;
}

TEST_F(RecorderPluginTest, HearsPagesUntilTheSessionCloses) {
  Page().refuses_tools = false;
  const std::string recording = StartRecording();
  AnswerTools();
  LetTimePass();
  SayError("The last words");
  OnCore([this] {
    Page().tools.at(1).back()->OnToolsClosed();
    Engine().OnClosed("closed");
  });
  WaitUntilFinished();
  EXPECT_TRUE(IsAnywhere("The last words"));
  EXPECT_EQ(Log(recording), "0: 1 error\n");
}

TEST_F(RecorderPluginTest, RecordsTheSoundOfTheActiveTab) {
  GoTo("http://a/", "Shop", kRed);
  const std::string recording = StartRecording();
  Show(kGreen);
  const int64_t start = NowUs();
  Play(start);
  Blindfold(true);
  // What must not be there plays on the right.
  Play(start + 100'000, 0, Side::kRight);
  const int64_t hidden_us = NowUs();
  LetTimePass();
  Blindfold(false);
  Play(hidden_us, 0, Side::kRight);  // It arrives only now.
  Show(kGreen);
  OpenTab();
  Show(kRed, NowUs(), 64, 1);
  std::this_thread::sleep_for(2 * kSoundMadeAhead);
  Play(NowUs(), 0, Side::kRight);  // Not the active tab any more.
  LetTimePass();
  Play(NowUs(), 1);
  LetTimePass();
  StopRecording();
  const auto peak = [](const std::vector<float>& samples) {
    return samples.empty() ? 0.0F
                           : *std::max_element(samples.begin(), samples.end());
  };
  int loud = 0;
  for (const recorder::ReadSound& sound : Video(recording).sounds) {
    loud += peak(sound.left) > 0.2F;
    EXPECT_LT(peak(sound.right), 0.05F) << sound.ms;
  }
  // Two pieces of 20 ms, which need not start where those of the file do.
  EXPECT_GE(loud, 2);
  EXPECT_LE(loud, 4);
  // Without sound the file has no track for it.
  const std::string silent = StartRecording({{"sound", false}});
  Show(kRed, NowUs(), 64, 1);
  Play(NowUs(), 1);
  StopRecording();
  EXPECT_EQ(Video(silent).codecs.size(), 1U);
}

TEST_F(RecorderPluginTest, StartsWithATabThatIsOpen) {
  GoTo("http://a/", "Shop", kRed);
  OpenTab();
  CloseTab(1);
  std::string recording = StartRecording();
  StopRecording();
  ReadVideo video = Video(recording);
  ASSERT_FALSE(video.pictures.empty());
  EXPECT_TRUE(Shows(video.pictures.front(), kRed));
  // The one acted in last, if that is open, and not the one opened last.
  OpenTab();
  Show(kBlue, NowUs(), 64, 2);
  GoTo("http://a/", "Shop", kGreen);
  recording = StartRecording();
  StopRecording();
  video = Video(recording);
  ASSERT_FALSE(video.pictures.empty());
  EXPECT_TRUE(Shows(video.pictures.front(), kGreen));
}

TEST_F(RecorderPluginTest, GoesOnWithAnOpenTabWhenTheActiveOneCloses) {
  GoTo("http://a/", "Shop", kRed);
  const std::string recording = StartRecording();
  const std::string popup = OpenTab();
  Show(kGreen, NowUs(), 64, 1);
  LetTimePass();
  CloseTab(1);
  LetTimePass();
  Show(kBlue);
  LetTimePass();
  // Neither a call for a tab that is gone brings it back, nor what a person
  // did there, which is told of a moment later.
  OnCore([&] {
    services_.sharing->Note(session_, services_.sharing->Period(session_),
                            {"input.click", popup, {{"x", "1"}}});
  });
  EXPECT_EQ(CodeOf("tab.goto", {{"tab", popup}, {"url", "http://b/"}}),
            "closed");
  Show(kRed);
  StopRecording();
  EXPECT_EQ(Colors(recording), "rgrbr");
}

TEST_F(RecorderPluginTest, CanStartUnderABlindfold) {
  GoTo("http://a/", "Shop", kRed);
  Blindfold(true);
  GoTo("http://bank/", kSecret, kBlue);
  const std::string recording = StartRecording();
  Show(kBlue);
  CodeOf("page.type", {{"tab", tab_}, {"text", kSecret}});
  Blindfold(false);
  Show(kGreen);
  StopRecording();
  EXPECT_FALSE(IsAnywhere(kSecret));
  const ReadVideo video = Video(recording);
  ASSERT_FALSE(video.pictures.empty());
  EXPECT_TRUE(Shows(video.pictures.front(), kGreen));
  EXPECT_EQ(History(recording),
            (std::vector<std::string>{"paused", "resumed"}));
}

TEST_F(RecorderPluginTest, KeepsNothingOfAStepAroundABlindfold) {
  GoTo("http://a/", "Shop", kRed);
  const std::string recording = StartRecording();
  const Pending around =
      Begin("tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  Blindfold(true);
  Blindfold(false);
  OnCore([this] {
    Engine().OnTitleChanged(1, ++document_, kSecret);
    Engine().OnNavigationComplete(1, ++request_, document_, 200);
  });
  Get(around);
  StopRecording();
  EXPECT_FALSE(IsAnywhere(kSecret));
  EXPECT_EQ(History(recording),
            (std::vector<std::string>{"paused", "blindfold.on withheld",
                                      "resumed", "tab.goto withheld"}));
}

// A person may look at it when the blindfold is over.
TEST_F(RecorderPluginTest, KeepsNothingThatAPersonFindsLater) {
  GoTo("http://a/", "Shop", kRed);
  const std::string recording = StartRecording();
  Blindfold(true);
  const auto page = engine_->sessions.back()->requests();
  OnCore([&] {
    page->OnDownload(1, "d", {kSecret, "text/plain", "http://bank/"});
    page->OnDownloadBytes("d", 0, kSecret);
  });
  Blindfold(false);
  OnCore([&] { page->OnDownloadComplete("d"); });
  const Json session = {{"session", session_}};
  const Json list = CallAsPerson("download.list", session)["downloads"];
  ASSERT_EQ(list.size(), 1U);
  EXPECT_EQ(list[0]["name"], kSecret);
  const Json read =
      CallAsPerson("download.read",
                   {{"session", session_}, {"download", list[0]["download"]}});
  EXPECT_EQ(read["text"], kSecret);
  CallAsPerson("events.read", session);
  StopRecording();
  EXPECT_FALSE(IsAnywhere(kSecret));
  const std::vector<std::string> history = History(recording);
  EXPECT_EQ(
      std::count(history.begin(), history.end(), "download.read withheld"), 1);
}

// Addresses, titles, popups, the clipboard and what a person types into a
// viewer, which is told of only later.
TEST_F(RecorderPluginTest, KeepsNothingOfWhatAPersonDoesInPrivate) {
  const std::string secret_url = std::string("http://") + kSecret + "/";
  const Json session = {{"session", session_}};
  const std::string recording = StartRecording();
  GoTo("http://a/", "Shop", kRed);
  Blindfold(true);
  CallAsPerson("control.take", session);
  const uint64_t period = services_.sharing->Period(session_);
  const Pending going =
      Begin("tab.goto", {{"tab", tab_}, {"url", secret_url}}, kAnn);
  OnCore([&] {
    Engine().OnTitleChanged(1, ++document_, kSecret);
    Engine().OnNavigationState(1, {secret_url, false, false, false});
    Engine().OnNavigationComplete(1, ++request_, document_, 200);
    Engine().OnPopupOffered(1, 7, secret_url);
  });
  EXPECT_EQ(Get(going)["title"], kSecret);
  CallAsPerson("clipboard.write", {{"session", session_}, {"text", kSecret}});
  const std::string popup = popup_;
  Blindfold(false);
  OnCore([&] {
    services_.sharing->Note(session_, period,
                            {"input.paste", tab_, {{"text", kSecret}}});
  });
  const Json list = CallAsPerson("session.list", Json::object());
  EXPECT_EQ(list["sessions"][0]["tabs"][0]["url"], secret_url);
  const Pending accepting = Begin("popup.accept", {{"popup", popup}}, kAnn);
  OnCore(
      [this] { Engine().OnViewReady(engine_->sessions.back()->views.back()); });
  EXPECT_TRUE(Get(accepting).contains("tab"));
  CallAsPerson("clipboard.read", session);
  CallAsPerson("events.read", session);
  CallAsPerson("control.give", session);
  CodeOf("tab.resize", {{"tab", tab_}, {"width", -1}, {"height", 1}});
  StopRecording();
  EXPECT_FALSE(IsAnywhere(kSecret));
  // It is on another page than before, and nobody has told on which.
  const Json steps = Call("recording.steps", {{"recording", recording}});
  const Json& last = steps["steps"].back();
  EXPECT_EQ(last["command"], "tab.resize");
  EXPECT_FALSE(last.contains("page")) << last;
}

TEST_F(RecorderPluginTest, FollowsWhatAPersonDoesInAViewer) {
  GoTo("http://a/", "Shop", kRed);
  OpenTab();
  Show(kGreen, NowUs(), 64, 1);
  const std::string recording = StartRecording();
  // Live input is no call.
  OnCore([this] {
    services_.sharing->Note(session_, services_.sharing->Period(session_),
                            {"input.click", tab_, {{"x", "1"}}});
  });
  LetTimePass();
  // One that is opened under a blindfold is the active one after it.
  Blindfold(true);
  const Pending opening = Begin("tab.open", {{"session", session_}}, kAnn);
  OnCore(
      [this] { Engine().OnViewReady(engine_->sessions.back()->views.back()); });
  Get(opening);
  LetTimePass();
  Blindfold(false);
  Show(kBlue, NowUs(), 64, 2);
  StopRecording();
  EXPECT_EQ(Colors(recording), "gr-b");
  EXPECT_EQ(History(recording),
            (std::vector<std::string>{"event", "paused",
                                      "blindfold.on withheld", "resumed"}));
}

TEST_F(RecorderPluginTest, HoldsWhatIsAskedFor) {
  GoTo("http://a/", "Shop", kRed);
  const std::string only_steps = StartRecording({{"video", false}});
  GoTo("http://b/", "Shop", kGreen);
  Json ended = StopRecording();
  EXPECT_EQ(ended["steps"], 1);
  EXPECT_FALSE(ended.contains("video"));
  const std::string only_video = StartRecording({{"steps", false}});
  EXPECT_NE(only_steps, only_video);
  GoTo("http://c/", "Shop", kRed);
  ended = StopRecording();
  EXPECT_FALSE(ended.contains("steps"));
  EXPECT_EQ(ended["video"].size(), 1U);
  EXPECT_EQ(CodeOf("recording.start",
                   {{"session", session_}, {"steps", false}, {"video", false}}),
            "not-started");
}

TEST_F(RecorderPluginTest, SaysWhatIsWrong) {
  const Json session = {{"session", session_}};
  EXPECT_EQ(CodeOf("recording.start", {{"session", "s-none"}}),
            "unknown-session");
  EXPECT_EQ(CodeOf("recording.stop", session), "not-recording");
  const std::string recording = StartRecording();
  EXPECT_EQ(CodeOf("recording.start", session), "already-recording");
  EXPECT_EQ(CodeOf("recording.delete", {{"recording", recording}}),
            "not-deleted");
  EXPECT_EQ(CodeOf("recording.step", {{"recording", recording}, {"step", 9}}),
            "unknown-step");
  EXPECT_EQ(CodeOf("recording.compare",
                   {{"recording", recording}, {"first", 8}, {"second", 9}}),
            "unknown-step");
  Call("page.read", {{"tab", "t-none"}});
  CodeOf("tab.resize", {{"tab", tab_}, {"width", -1}, {"height", 1}});
  StopRecording();
  EXPECT_EQ(
      CodeOf("recording.picture", {{"recording", recording}, {"step", 1}}),
      "no-picture");
  for (const std::string command : {"recording.steps", "recording.delete"}) {
    for (const std::string id : {"none", "..", "", "a/b"}) {
      EXPECT_EQ(CodeOf(command, {{"recording", id}}), "unknown-recording");
    }
  }
}

TEST_F(RecorderPluginTest, KeepsTheCallThatClosesTheSession) {
  GoTo("http://a/", "Shop", kRed);
  const std::string recording = StartRecording();
  const Pending closing = Begin("session.close", {{"session", session_}});
  OnCore([this] { Engine().OnClosed("closed"); });
  EXPECT_FALSE(Get(closing).contains("error"));
  WaitUntilFinished();
  EXPECT_EQ(History(recording),
            (std::vector<std::string>{"event", "session.close unfinished"}));
}

TEST_F(RecorderPluginTest, StopSaysThatTheEndCouldNotBeWritten) {
  GoTo("http://a/", "Shop", kRed);
  const std::string recording =
      StartRecording({{"console", false}, {"network", false}});
  GoTo("http://b/", "Shop", kGreen);
  LetTimePass();
  const std::string index = folder_ / (recording + "/recording.json");
  // In the way of the new index, as soon as nobody writes one.
  std::error_code busy;
  while (!std::filesystem::create_directory(index + ".new", busy)) {
    std::this_thread::yield();
  }
  const Json ended = StopRecording();
  EXPECT_EQ(ended.value("problems", Json()),
            Json::array({"Cannot write " + index + ": File exists."}));
  EXPECT_EQ(ended["steps"], 1);
  EXPECT_EQ(ended["video"], Json::array({"video-1.webm"}));
  EXPECT_GT(ended["seconds"], 0);
}

TEST_F(RecorderPluginTest, ARecordingWithUnreadableStepsCanOnlyBeDeleted) {
  const Json recording = {{"recording", StartRecording()}};
  const std::filesystem::path steps =
      std::filesystem::path(StopRecording()["folder"].get<std::string>()) /
      "steps.jsonl";
  std::filesystem::remove(steps);
  EXPECT_EQ(CodeOf("recording.steps", recording), "");
  std::filesystem::create_directory(steps);
  EXPECT_EQ(CodeOf("recording.steps", recording), "unreadable-recording");
  EXPECT_EQ(CodeOf("recording.delete", recording), "");
  EXPECT_EQ(CodeOf("recording.delete", recording), "unknown-recording");
}

TEST_F(RecorderPluginTest, EndsWithTheSession) {
  GoTo("http://a/", "Shop", kRed);
  StartRecording();
  OnCore([this] { Engine().OnClosed("failed"); });
  EXPECT_EQ(CodeOf("recording.stop", {{"session", session_}}), "not-recording");
  WaitUntilFinished();
  const Json list = Call("recording.list", Json::object())["recordings"];
  ASSERT_EQ(list.size(), 1U);
  EXPECT_EQ(list[0]["session"], session_);
}

TEST_F(RecorderPluginTest, IsCompleteWhenT1000Stops) {
  GoTo("http://a/", "Shop", kRed);
  const std::string recording = StartRecording();
  GoTo("http://b/", "Shop", kGreen);
  LetTimePass();
  host_->Stop();
  const ReadVideo video = Video(recording);
  EXPECT_GT(video.duration_ms, 0);
  ASSERT_FALSE(video.pictures.empty());
  EXPECT_TRUE(Shows(video.pictures.back(), kGreen));
  EXPECT_TRUE(IsAnywhere("http://b/"));
  EXPECT_FALSE(std::filesystem::exists(folder_ / (recording + "/.writing")));
}

}  // namespace
}  // namespace t1000
