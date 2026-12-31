// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_UNIT_FAKE_ENGINE_H_
#define T1000_TESTS_UNIT_FAKE_ENGINE_H_

#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "commands/json.h"
#include "engine/engine.h"

namespace t1000 {

// Records what it is asked to do. The test sends the events.
class FakeEngineSession final : public EngineSession {
 public:
  FakeEngineSession(const EngineSessionOptions& session_options,
                    std::weak_ptr<EngineSessionEvents> receiver)
      : options(session_options), events_(std::move(receiver)) {}

  bool Accept() override {
    calls.push_back("accept");
    return accepts;
  }
  bool CreateView(EngineViewId view,
                  const ViewSize& size,
                  std::shared_ptr<EngineViewStream> stream) override {
    calls.push_back("create " + std::to_string(size.width) + "x" +
                    std::to_string(size.height));
    if (creates_views) {
      views.push_back(view);
      streams.push_back(std::move(stream));
    }
    return creates_views;
  }
  uint64_t Navigate(EngineViewId view, const std::string& url) override {
    return Ask(view, "go " + url);
  }
  uint64_t GoBack(EngineViewId view) override { return Ask(view, "back"); }
  uint64_t GoForward(EngineViewId view) override {
    return Ask(view, "forward");
  }
  uint64_t Reload(EngineViewId view, bool ignore_cache) override {
    return Ask(view, ignore_cache ? "reload without cache" : "reload");
  }
  void Stop(EngineViewId) override { calls.push_back("stop"); }
  void ResizeView(EngineViewId, const ViewSize& size) override {
    calls.push_back("resize " + std::to_string(size.width) + "x" +
                    std::to_string(size.height));
  }
  bool AcceptPopup(EnginePopupId popup,
                   EngineViewId view,
                   const ViewSize&,
                   std::shared_ptr<EngineViewStream> stream) override {
    calls.push_back("accept popup " + std::to_string(popup));
    if (accepts_popups) {
      views.push_back(view);
      streams.push_back(std::move(stream));
    }
    return accepts_popups;
  }
  void RefusePopup(EnginePopupId popup) override {
    calls.push_back("refuse popup " + std::to_string(popup));
  }
  void CloseView(EngineViewId) override { calls.push_back("close view"); }
  void Close() override { calls.push_back("close"); }
  void Terminate() override { calls.push_back("terminate"); }
  void HandlePageRequests(std::weak_ptr<PageRequests> receiver) override {
    page_requests_ = std::move(receiver);
  }
  uint64_t SendInput(EngineViewId,
                     const std::string& source,
                     uint64_t document,
                     uint64_t geometry,
                     const Input& input) override {
    inputs.push_back({source, document, geometry, input});
    return takes_input ? inputs.size() : 0;
  }
  bool AnswerDialog(EngineViewId,
                    uint64_t id,
                    bool accept,
                    const std::string& text) override {
    calls.push_back("dialog " + std::to_string(id) +
                    (accept ? " yes " + text : " no"));
    return answers_dialogs;
  }
  void AnnounceClipboardChange() override {
    calls.push_back("clipboard changed");
  }
  void OpenTools(EngineViewId view,
                 std::shared_ptr<EngineToolsReceiver> receiver) override {
    tools[view].push_back(std::move(receiver));
    if (opens_tools) {
      open_tools.insert(view);
    }
  }
  bool SendToTools(EngineViewId view, const std::string& message) override {
    if (!open_tools.contains(view)) {
      return false;
    }
    tools_commands[view].push_back(message);
    const Json command = Json::parse(message);
    if (!AnswerAboutHistory(view, command) && refuses_tools) {
      tools.at(view).back()->OnToolsMessage(Json{
          {"id", command.at("id")},
          {"error",
           {{"message", "not allowed"}}}}.dump());
    }
    return true;
  }
  void RequestPage(EngineViewId) override { calls.push_back("request page"); }
  bool CanPausePages() const override { return can_pause; }
  void PausePage(EngineViewId view) override {
    calls.push_back("pause page");
    paused_pages.insert(view);
  }
  void ResumePage(EngineViewId view) override {
    calls.push_back("resume page");
    paused_pages.erase(view);
    if (resume) {
      resume(view);
    }
  }
  void DescribeAgain(EngineViewId view) override {
    calls.push_back("describe again");
    if (describe) {
      describe(view);
    }
  }
  void CatchUp(EngineViewId view, uint64_t number) override {
    catch_ups.emplace_back(view, number);
  }
  void StartClock(EngineViewId) override { calls.push_back("start clock"); }
  void StartSound(EngineViewId) override { calls.push_back("start sound"); }

  // Also when they break, or the view closes.
  void CloseTools(EngineViewId view) override {
    open_tools.erase(view);
    tools.at(view).back()->OnToolsClosed();
  }

  std::shared_ptr<EngineSessionEvents> events() const { return events_.lock(); }
  std::shared_ptr<PageRequests> requests() const {
    return page_requests_.lock();
  }

  const EngineSessionOptions options;
  bool accepts = true;
  bool creates_views = true;
  bool accepts_urls = true;
  bool takes_input = true;
  bool answers_dialogs = true;
  struct SentInput {
    std::string source;
    uint64_t document = 0;
    uint64_t geometry = 0;
    Input input;
  };
  std::vector<SentInput> inputs;  // The number of the first one is 1.
  bool accepts_popups = true;
  std::vector<std::string> calls;
  std::function<void(EngineViewId view)> describe;  // Or empty.
  std::function<void(EngineViewId view)> resume;    // The same.
  bool can_pause = true;
  std::set<EngineViewId> paused_pages;
  // Not answered yet.
  std::vector<std::pair<EngineViewId, uint64_t>> catch_ups;
  std::vector<EngineViewId> views;  // In the order they were created.
  std::vector<std::shared_ptr<EngineViewStream>> streams;  // One for each.
  // For each view, those that were opened one after the other, and all that was
  // sent to them.
  std::map<EngineViewId, std::vector<std::shared_ptr<EngineToolsReceiver>>>
      tools;
  std::map<EngineViewId, std::vector<std::string>> tools_commands;
  bool refuses_tools = true;  // Else the test has to answer.
  bool opens_tools = true;
  std::set<EngineViewId> open_tools;  // Only these take commands.
  // What the tools say about the history of every view.
  struct History {
    size_t at = 0;
    std::vector<std::string> pages = {"http://a/"};
    bool answers = true;
    bool can_be_reset = true;
    int resets = 0;
  };
  History history;

 private:
  // False if it is about something else.
  bool AnswerAboutHistory(EngineViewId view, const Json& command) {
    Json answer = {{"id", command["id"]}, {"result", Json::object()}};
    if (command["method"] == "Page.resetNavigationHistory") {
      ++history.resets;
      if (history.can_be_reset) {
        history.pages = {history.pages.at(history.at)};
        history.at = 0;
      }
    } else if (command["method"] == "Page.getNavigationHistory") {
      Json entries = Json::array();
      for (const std::string& url : history.pages) {
        entries.push_back({{"id", entries.size()}, {"url", url}});
      }
      answer["result"] = {{"currentIndex", history.at},
                          {"entries", std::move(entries)}};
    } else {
      return false;
    }
    if (history.answers) {
      tools[view].back()->OnToolsMessage(answer.dump());
    }
    return true;
  }

  uint64_t Ask(EngineViewId view, const std::string& call) {
    calls.push_back(call);
    return accepts_urls ? ++requests_[view] : 0;
  }

  const std::weak_ptr<EngineSessionEvents> events_;
  std::weak_ptr<PageRequests> page_requests_;
  std::map<EngineViewId, uint64_t> requests_;
};

class FakeEngine final : public Engine {
 public:
  std::shared_ptr<EngineSession> StartSession(
      const EngineSessionOptions& options,
      std::weak_ptr<EngineSessionEvents> events) override {
    if (!starts) {
      return nullptr;
    }
    sessions.push_back(
        std::make_shared<FakeEngineSession>(options, std::move(events)));
    return sessions.back();
  }

  bool OffersWriteProtection() const override {
    return offers_write_protection;
  }

  bool starts = true;
  bool offers_write_protection = true;
  std::vector<std::shared_ptr<FakeEngineSession>> sessions;
};

}  // namespace t1000

#endif  // T1000_TESTS_UNIT_FAKE_ENGINE_H_
