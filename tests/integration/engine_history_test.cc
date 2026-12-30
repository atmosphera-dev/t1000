// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What the developer tools of a real Alloy guest do to the history of a view,
// without the session manager. The manager relies on it.
#include <gtest/gtest.h>

#include <condition_variable>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "alloy/abi_check.h"
#include "core/task_queue.h"
#include "devtools/channel.h"
#include "engine/alloy_engine.h"
#include "page_server.h"
#include "session/private_history.h"
#include "session_fixture.h"

namespace t1000 {
namespace {

constexpr EngineViewId kView = 1;

class NoPictures final : public EngineViewStream {
 public:
  void OnGeometry(uint64_t, const ViewSize&) override {}
  void OnDropDown(const std::optional<ViewRect>&) override {}
  void OnPicture(const PictureInfo&, const PixelReader&) override {}
  void OnCardPicture(const PictureInfo&,
                     std::shared_ptr<CardPicture>) override {}
};

// One view with its tools, which are opened before it is ready.
class ViewWithTools final : public EngineSessionEvents,
                            public std::enable_shared_from_this<ViewWithTools> {
 public:
  explicit ViewWithTools(std::shared_ptr<TaskQueue> core)
      : core_(std::move(core)) {}

  // On the core thread:

  void Start(Engine& engine) {
    session_ = engine.StartSession({}, weak_from_this());
  }
  void OnPrepared(const ProtectionReached&,
                  const std::vector<std::string>&) override {
    session_->Accept();
  }
  void OnStateChanged(const std::string& state) override {
    if (state != kEngineStateActive) {
      return;
    }
    session_->CreateView(kView, {400, 300, 1}, std::make_shared<NoPictures>());
    tools_ = ToolsChannel::Create(core_, [this](const std::string& message) {
      return session_->SendToTools(kView, message);
    });
    tools_->Call("Page.enable", Json::object(), too_early_.Function());
    session_->OpenTools(kView, tools_->inbox());
    ToolsListener listener;
    listener.event = [this](const std::string& method, const Json&) {
      std::lock_guard lock(mutex_);
      ++heard_[method];
      changed_.notify_all();
    };
    tools_->Listen(std::move(listener));
    tools_->Call("Page.enable", Json::object(), enabled_.Function());
  }
  void OnClosed(const std::string&) override { closed_.Function()(true); }
  void OnViewReady(EngineViewId) override { ready_.Function()(true); }
  void OnViewClosed(EngineViewId, const std::string&) override {}
  void OnTitleChanged(EngineViewId, uint64_t, const std::string&) override {}
  void OnNavigationComplete(EngineViewId,
                            uint64_t request,
                            uint64_t,
                            int status) override {
    std::lock_guard lock(mutex_);
    ended_[request] = status;
    changed_.notify_all();
  }

  // For the test:

  ToolsAnswer Ask(const std::string& method,
                  const Json& given = Json::object()) {
    Pending<ToolsAnswer> answer;
    core_->Post(
        [&, done = answer.Function()] { tools_->Call(method, given, done); });
    return answer.Get();
  }

  // The status that it ends with.
  int Go(const std::function<uint64_t(EngineSession&)>& go) {
    std::promise<uint64_t> asked;
    core_->Post([&] { asked.set_value(go(*session_)); });
    const uint64_t request = asked.get_future().get();
    std::unique_lock lock(mutex_);
    EXPECT_TRUE(changed_.wait_for(lock, kPatience,
                                  [&] { return ended_.contains(request); }));
    return ended_[request];
  }

  // As Page.getNavigationHistory answers.
  Json History() { return Ask("Page.getNavigationHistory").result; }

  // Removes all but the page that is open.
  bool Clear() {
    Pending<bool> cleared;
    core_->Post([&, done = cleared.Function()] {
      ClearHistory(*tools_, [done](bool confirmed) { done(confirmed); });
    });
    return cleared.Get();
  }

  // Ends the tools, and opens new ones as soon as they have ended.
  void OpenToolsAnew() {
    Pending<bool> ended;
    core_->Post([&, done = ended.Function()] {
      ToolsListener listener;
      listener.ended = [this, done] {
        tools_ =
            ToolsChannel::Create(core_, [this](const std::string& message) {
              return session_->SendToTools(kView, message);
            });
        session_->OpenTools(kView, tools_->inbox());
        done(true);
      };
      tools_->Listen(std::move(listener));
      session_->CloseTools(kView);
    });
    EXPECT_TRUE(ended.Get());
  }

  // Where the view is when |script| had time to work.
  std::string RunInPage(const std::string& script) {
    const ToolsAnswer answer =
        Ask("Runtime.evaluate",
            {{"expression", script + ";new Promise(done => setTimeout(() => "
                                     "done(location.pathname), 500))"},
             {"awaitPromise", true}});
    return answer.result.contains("result")
               ? answer.result["result"].value("value", "")
               : "somewhere else: " + answer.error;
  }

  int Heard(const std::string& method) {
    std::lock_guard lock(mutex_);
    return heard_[method];
  }

  void Close() {
    core_->Post([this] { session_->Close(); });
    closed_.Get();
  }

  Pending<ToolsAnswer> too_early_;
  Pending<ToolsAnswer> enabled_;
  Pending<bool> ready_;

 private:
  const std::shared_ptr<TaskQueue> core_;
  std::shared_ptr<EngineSession> session_;
  std::shared_ptr<ToolsChannel> tools_;
  Pending<bool> closed_;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::map<uint64_t, int> ended_;     // Guarded by |mutex_|.
  std::map<std::string, int> heard_;  // Likewise.
};

TEST(EngineHistoryTest, NothingIsLeftOfAHistoryThatWasReset) {
  ASSERT_TRUE(CheckAlloyAbi().matches);
  PageServer server;
  CoreThread core;
  AlloyEngine engine(core.queue());
  const auto view = std::make_shared<ViewWithTools>(core.queue());
  core.queue()->Post([&] { view->Start(engine); });
  ASSERT_TRUE(view->ready_.Get());
  EXPECT_EQ(view->too_early_.Get().state, ToolsAnswer::State::kNotSent);

  const auto go_to = [&](const std::string& path) {
    EXPECT_EQ(view->Go([url = server.Url(path)](EngineSession& session) {
      return session.Navigate(kView, url);
    }),
              200)
        << path;
  };
  const auto back = [&] {
    return view->Go(
        [](EngineSession& session) { return session.GoBack(kView); });
  };
  const auto forward = [&] {
    return view->Go(
        [](EngineSession& session) { return session.GoForward(kView); });
  };

  go_to("/page/one");
  EXPECT_EQ(view->enabled_.Get().state, ToolsAnswer::State::kDone);
  go_to("/page/two");
  go_to("/page/three");
  EXPECT_GE(view->Heard("Page.frameNavigated"), 1) << "Page is on";
  EXPECT_EQ(view->History()["entries"].size(), 3u);
  // Nor does the browser bring back a page that it has kept as it was.
  EXPECT_TRUE(view->Clear());
  Json history = view->History();
  EXPECT_EQ(history["currentIndex"], 0);
  ASSERT_EQ(history["entries"].size(), 1u) << history;
  EXPECT_EQ(history["entries"][0]["url"], server.Url("/page/three"));
  EXPECT_EQ(back(), kNavigationAborted);
  EXPECT_EQ(view->RunInPage("history.back()"), "/page/three");
  EXPECT_EQ(view->RunInPage("history.go(-2)"), "/page/three");

  // The same for what is ahead.
  go_to("/page/four");
  go_to("/page/five");
  EXPECT_GE(back(), 0);
  EXPECT_GE(back(), 0);
  history = view->History();
  EXPECT_EQ(history["currentIndex"], 0);
  EXPECT_EQ(history["entries"].size(), 3u);
  EXPECT_TRUE(view->Clear());
  EXPECT_EQ(forward(), kNavigationAborted);
  EXPECT_EQ(view->RunInPage("history.forward()"), "/page/three");

  // T1000 does this if they do not answer.
  view->OpenToolsAnew();
  EXPECT_EQ(view->History()["entries"].size(), 1u);
  view->Close();
}

}  // namespace
}  // namespace t1000
