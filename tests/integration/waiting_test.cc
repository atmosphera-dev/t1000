// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Waiting for things to happen on real pages in a real Alloy guest.
#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>

#include "alloy/abi_check.h"
#include "core/task_queue.h"
#include "engine/alloy_engine.h"
#include "page_server.h"
#include "print_types.h"
#include "session/journal_feed.h"
#include "session/waiting.h"

namespace t1000 {
namespace {

using std::chrono::seconds;

// Only a stuck test waits this long.
constexpr seconds kPatience{90};
const Caller kAgent{"test", CallerKind::kAgent};

class WaitingPageTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(CheckAlloyAbi().matches);
    core_.emplace();
    const auto queue = core_->queue();
    manager_ = std::make_shared<SessionManager>(
        queue, std::make_shared<AlloyEngine>(queue));
    journals_ = std::make_shared<SessionJournals>(queue);
    sharing_ = std::make_shared<Sharing>(journals_);
    KeepJournals(*manager_, sharing_);
    OnCore([&] { waits_.emplace(queue, manager_, journals_, sharing_); });
    const auto session = Get<OpenSessionResult>(
        [&](auto done) { manager_->OpenSession({}, done); });
    // See "Known problem" in docs/DEVELOPMENT.md.
    ASSERT_FALSE(session.error)
        << (session.engine_reason == "failed" &&
                    session.protection.filesystem.empty()
                ? "KNOWN ALLOY START FAILURE"
                : "the session did not start");
    session_ = session.session;
    const auto tab = Get<OpenTabResult>(
        [&](auto done) { manager_->OpenTab(session_, {}, done); });
    ASSERT_FALSE(tab.error);
    tab_ = tab.tab;
  }

  void TearDown() override {
    if (!core_) {
      return;  // The wrong Alloy.
    }
    Get<bool>([&](auto done) { manager_->Shutdown([done] { done(true); }); });
    OnCore([&] { waits_.reset(); });
    core_->Stop();
  }

  template <typename Result>
  static Result Take(std::future<Result> future) {
    if (future.wait_for(kPatience) != std::future_status::ready) {
      ADD_FAILURE() << "no result";
      return Result();
    }
    return future.get();
  }

  // What |start| gives to the function it is passed.
  template <typename Result>
  static std::future<Result> Begin(
      const std::function<void(std::function<void(const Result&)>)>& start) {
    const auto promise = std::make_shared<std::promise<Result>>();
    start([promise](const Result& result) { promise->set_value(result); });
    return promise->get_future();
  }

  template <typename Result>
  static Result Get(
      const std::function<void(std::function<void(const Result&)>)>& start) {
    return Take(Begin<Result>(start));
  }

  void OnCore(const std::function<void()>& action) {
    Get<bool>([&](auto done) {
      core_->queue()->Post([&action, done] {
        action();
        done(true);
      });
    });
  }

  // Returns when the wait has started.
  std::future<WaitResult> Start(WaitOptions options) {
    options.session = session_;
    options.tab = tab_;
    std::future<WaitResult> future;
    OnCore([&] {
      future = Begin<WaitResult>(
          [&](auto done) { waits_->Start(kAgent, options, done); });
    });
    return future;
  }

  std::future<WaitResult> StartForText(const std::string& text,
                                       seconds limit = kPatience) {
    WaitOptions options;
    options.what = WaitFor::kElement;
    options.element.text = text;
    options.time_limit = limit;
    return Start(options);
  }

  // A page that adds a button once the server lets it.
  void OpenSlowPage() {
    server_.SetPage("/slow", R"(<!doctype html><p id="state">Working</p>
<script>
fetch('/held').then(() => {
  document.getElementById('state').remove();
  document.body.insertAdjacentHTML('beforeend', '<button>Done</button>');
});
</script>)");
    const auto page = Get<NavigationResult>([&](auto done) {
      manager_->GoToUrl(tab_, server_.Url("/slow"), done);
    });
    EXPECT_TRUE(EndedAs(page, NavigationOutcome::kLoaded));
    ASSERT_TRUE(server_.WaitForHeldRequest());
  }

  PageServer server_;
  std::optional<CoreThread> core_;
  std::shared_ptr<SessionManager> manager_;
  std::shared_ptr<SessionJournals> journals_;
  std::shared_ptr<Sharing> sharing_;
  std::optional<Waits> waits_;
  std::string session_;
  std::string tab_;
};

TEST_F(WaitingPageTest, WaitsForWhatAScriptDoesLater) {
  OpenSlowPage();
  EXPECT_EQ(Take(Start({})).outcome, WaitOutcome::kFound) << "it has loaded";
  EXPECT_EQ(Take(StartForText("Working")).outcome, WaitOutcome::kFound);
  WaitOptions gone;
  gone.what = WaitFor::kNoElement;
  gone.element.text = "Working";
  gone.time_limit = kPatience;
  auto no_text = Start(gone);
  auto button = StartForText("Done");
  EXPECT_EQ(button.wait_for(seconds(1)), std::future_status::timeout);
  server_.Release();
  const WaitResult found = Take(std::move(button));
  EXPECT_EQ(found.outcome, WaitOutcome::kFound);
  ASSERT_TRUE(found.element);
  EXPECT_EQ(found.element->text,
            "- button \"Done\" [ref=" + found.element->ref + "]");
  EXPECT_EQ(Take(std::move(no_text)).outcome, WaitOutcome::kFound);
  EXPECT_FALSE(Get<LocateResult>([&](auto done) {
                 manager_->LocateElement(tab_, found.element->ref, done);
               }).error);
}

TEST_F(WaitingPageTest, GivesUpAtTheTimeLimit) {
  OpenSlowPage();
  const WaitResult result = Take(StartForText("Done", seconds(2)));
  EXPECT_EQ(result.outcome, WaitOutcome::kTimeout);
  EXPECT_FALSE(result.element);
}

TEST_F(WaitingPageTest, ABlindfoldEndsAWaitAndDropsASnapshotOnItsWay) {
  OpenSlowPage();
  auto button = StartForText("Done");
  uint64_t period = 0;
  std::future<ReadPageResult> page;
  OnCore([&] {
    period = sharing_->Period(session_);
    page = Begin<ReadPageResult>(
        [&](auto done) { manager_->ReadPage(tab_, {}, done); });
    EXPECT_FALSE(sharing_->TurnBlindfoldOn(kAgent, session_));
  });
  server_.Release();
  EXPECT_EQ(Take(std::move(button)).outcome, WaitOutcome::kBlindfolded);
  EXPECT_FALSE(Take(std::move(page)).error);
  OnCore([&] {
    EXPECT_FALSE(sharing_->MayHandOver(kAgent, session_, period));
    EXPECT_FALSE(sharing_->TurnBlindfoldOff(kAgent, session_));
    EXPECT_FALSE(sharing_->MayHandOver(kAgent, session_, period));
  });
  EXPECT_EQ(Take(StartForText("Done")).outcome, WaitOutcome::kFound);
}

}  // namespace
}  // namespace t1000
