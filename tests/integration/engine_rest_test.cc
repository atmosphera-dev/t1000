// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What a real Alloy guest leaves out while nobody reads its page or listens to
// it, without the session manager. The manager relies on it.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "alloy/abi_check.h"
#include "core/task_queue.h"
#include "devtools/channel.h"
#include "engine/alloy_engine.h"
#include "page_server.h"
#include "session_fixture.h"

namespace t1000 {
namespace {

using std::chrono::seconds;
using Time = std::chrono::steady_clock::time_point;

constexpr EngineViewId kView = 1;

// Counts on and on.
constexpr const char* kCounting = R"html(<!doctype html><p id=n>count 0</p>
<script>let n = 0;
setInterval(() => document.getElementById('n').textContent = 'count ' + ++n, 50);
</script>)html";

constexpr const char* kPlay = R"js(
const sound = new AudioContext(), tone = sound.createOscillator();
tone.connect(sound.destination); tone.start(); sound.resume();)js";

// Listens only while the test wants it.
class Listener final : public EngineViewStream {
 public:
  void OnGeometry(uint64_t, const ViewSize&) override {}
  void OnDropDown(const std::optional<ViewRect>&) override {}
  void OnPicture(const PictureInfo&, const PixelReader&) override {}
  void OnCardPicture(const PictureInfo&,
                     std::shared_ptr<CardPicture>) override {}
  void OnSound(const SoundInfo&, const SampleReader&) override { ++heard; }
  // The engine asks for each piece that the guest has sent.
  bool WantsSound() const override {
    ++sent;
    return wants;
  }

  std::atomic<int> heard = 0;
  mutable std::atomic<int> sent = 0;
  std::atomic<bool> wants = true;
};

struct Told {
  bool is_complete = false;
  std::optional<Time> made;  // At the earliest.
  int count = -1;            // That the page shows, or -1.
};

int CountIn(const PageUpdate& update) {
  for (const PageFrame& frame : update.frames) {
    for (const PageNode& node : frame.nodes) {
      if (node.name.starts_with("count ")) {
        return std::atoi(node.name.c_str() + 6);
      }
    }
  }
  return -1;
}

class View final : public EngineSessionEvents,
                   public std::enable_shared_from_this<View> {
 public:
  explicit View(std::shared_ptr<TaskQueue> core) : core_(std::move(core)) {}

  // On the core thread:

  void Start(Engine& engine) {
    session_ = engine.StartSession({}, weak_from_this());
  }
  void OnPrepared(const ProtectionReached&,
                  const std::vector<std::string>&) override {
    session_->Accept();
  }
  void OnStateChanged(const std::string& state) override {
    if (state == kEngineStateActive) {
      session_->CreateView(kView, {400, 300, 1}, listener);
      tools_ = ToolsChannel::Create(core_, [this](const std::string& message) {
        return session_->SendToTools(kView, message);
      });
      session_->OpenTools(kView, tools_->inbox());
    }
  }
  void OnClosed(const std::string&) override { closed_.Function()(true); }
  void OnViewReady(EngineViewId) override { ready.Function()(true); }
  void OnViewClosed(EngineViewId, const std::string&) override {}
  void OnTitleChanged(EngineViewId, uint64_t, const std::string&) override {}
  void OnNavigationComplete(EngineViewId, uint64_t, uint64_t, int) override {
    loaded.Function()(true);
  }
  void OnPageUpdate(EngineViewId, PageUpdate update) override {
    const auto made = update.clock->ToMachineTime(update.capture_time_us);
    std::lock_guard lock(mutex_);
    told_.push_back({update.complete,
                     made
                         ? std::optional<Time>(std::chrono::microseconds(*made))
                         : std::nullopt,
                     CountIn(update)});
    changed_.notify_all();
  }

  // For the test:

  void Do(std::function<void(EngineSession&)> act) {
    core_->Post([this, act = std::move(act)] { act(*session_); });
  }
  void Run(const std::string& script) {
    Pending<ToolsAnswer> answer;
    core_->Post([&, done = answer.Function()] {
      tools_->Call("Runtime.evaluate",
                   {{"expression", script}, {"userGesture", true}}, done);
    });
    answer.Get();
  }
  size_t Updates() {
    std::lock_guard lock(mutex_);
    return told_.size();
  }
  // The first one after so many that |right| is true for.
  Told WaitFor(size_t after, const std::function<bool(const Told&)>& right) {
    std::unique_lock lock(mutex_);
    size_t next = after;
    const bool is_there = changed_.wait_for(lock, kPatience, [&] {
      while (next < told_.size() && !right(told_[next])) {
        ++next;
      }
      return next < told_.size();
    });
    EXPECT_TRUE(is_there);
    return is_there ? told_[next] : Told();
  }
  void Close() {
    core_->Post([this] {
      // None if the test has not come that far.
      session_ ? session_->Close() : OnClosed("");
    });
    closed_.Get();
  }

  const std::shared_ptr<Listener> listener = std::make_shared<Listener>();
  Pending<bool> ready;
  Pending<bool> loaded;

 private:
  const std::shared_ptr<TaskQueue> core_;
  std::shared_ptr<EngineSession> session_;
  std::shared_ptr<ToolsChannel> tools_;
  Pending<bool> closed_;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::vector<Told> told_;  // Guarded by |mutex_|.
};

class EngineRestTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(CheckAlloyAbi().matches);
    server_.SetPage("/counting", kCounting);
    core_.queue()->Post([this] { view_->Start(engine_); });
    ASSERT_TRUE(view_->ready.Get());
    view_->Do([url = server_.Url("/counting")](EngineSession& session) {
      session.Navigate(kView, url);
    });
    ASSERT_TRUE(view_->loaded.Get());
  }
  void TearDown() override { view_->Close(); }

  PageServer server_;
  CoreThread core_;
  AlloyEngine engine_{core_.queue()};
  const std::shared_ptr<View> view_ = std::make_shared<View>(core_.queue());
};

const auto kAny = [](const Told&) { return true; };

TEST_F(EngineRestTest, TellsNothingOfAPausedPageAndAllOfItAfterwards) {
  // Until then an update does not tell when it was made.
  const Time deadline = std::chrono::steady_clock::now() + kPatience;
  for (size_t seen = 0; !view_->WaitFor(seen, kAny).made;) {
    ASSERT_LT(std::chrono::steady_clock::now(), deadline);
    view_->Do([](EngineSession& session) { session.StartClock(kView); });
    seen = view_->Updates();
  }
  view_->WaitFor(view_->Updates(), [](const Told& told) {
    return told.count > 0 && !told.is_complete;
  });
  view_->Do([](EngineSession& session) { session.PausePage(kView); });
  // What was on its way may still come.
  std::this_thread::sleep_for(seconds(1));
  const size_t before = view_->Updates();
  const Time paused = std::chrono::steady_clock::now();
  std::this_thread::sleep_for(seconds(2));
  EXPECT_EQ(view_->Updates(), before) << "the page has counted on";

  view_->Do([](EngineSession& session) { session.ResumePage(kView); });
  const Told first = view_->WaitFor(before, kAny);
  EXPECT_TRUE(first.is_complete);
  ASSERT_TRUE(first.made);
  // This is the earliest that it can have been, so it may be a little before
  // the page was asked to go on. PageNeed asks once more then.
  EXPECT_GT(*first.made, paused);
  EXPECT_GT(first.count, 20) << "as it is now";
  EXPECT_GT(view_->WaitFor(before + 1, kAny).count, first.count);
}

TEST_F(EngineRestTest, TakesTheSoundOnlyWhileSomebodyListens) {
  Listener& listener = *view_->listener;
  const auto start = [this] {
    view_->Do([](EngineSession& session) { session.StartSound(kView); });
  };
  const auto wait_until_heard = [&](int count) {
    const Time deadline = std::chrono::steady_clock::now() + kPatience;
    while (listener.heard < count &&
           std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_GE(listener.heard, count);
  };
  view_->Run(kPlay);
  // The clock alone needs no sound.
  view_->Do([](EngineSession& session) { session.StartClock(kView); });
  std::this_thread::sleep_for(seconds(1));
  EXPECT_EQ(listener.sent, 0);

  start();
  wait_until_heard(20);
  listener.wants = false;
  std::this_thread::sleep_for(seconds(1));
  const int sent = listener.sent;
  const int heard = listener.heard;
  std::this_thread::sleep_for(seconds(1));
  EXPECT_EQ(listener.sent, sent) << "the guest still sends it";

  listener.wants = true;
  start();
  wait_until_heard(heard + 20);
}

}  // namespace
}  // namespace t1000
