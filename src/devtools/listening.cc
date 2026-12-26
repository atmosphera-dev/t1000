// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/listening.h"

#include <cstddef>

namespace t1000 {
namespace {

constexpr const char* kOldObjects = "t1000-old";  // Their group.

bool IsMainFrameNavigated(const std::string& method, const Json& parameters) {
  const Json::json_pointer parent("/frame/parentId");
  return method == "Page.frameNavigated" && !parameters.contains(parent);
}

// Whether |value| is an object of which only the name is known.
bool LacksContent(const Json& value) {
  return value.is_object() && value.value("type", "") == "object" &&
         value.contains("objectId") && value["objectId"].is_string() &&
         !value.contains("preview") && value.value("subtype", "") != "error";
}

}  // namespace

PageListening::PageListening(std::function<void(const std::string&)> start,
                             std::function<void(const Event&)> hear)
    : start_(std::move(start)), hear_(std::move(hear)) {}

void PageListening::Start(const std::shared_ptr<ToolsChannel>& channel,
                          std::function<void()> done) {
  if (state_ == State::kOn || state_ == State::kBroken) {
    return done();
  }
  waiting_.push_back(std::move(done));
  if (state_ == State::kStarting) {
    return;
  }
  state_ = State::kStarting;
  channel_ = channel;
  const auto weak = weak_from_this();
  channel_->Call("Page.getFrameTree", Json::object(),
                 [weak](const ToolsAnswer& answer) {
                   const Json::json_pointer id("/frameTree/frame/id");
                   if (const auto alive = weak.lock()) {
                     alive->start_(answer.result.value(id, ""));
                   }
                 });
  channel_->Call("Runtime.enable", Json::object(), nullptr);
  // One message may have 64 MiB, and a text can get longer in JSON.
  channel_->Call(
      "Network.enable",
      {{"maxTotalBufferSize", 50 << 20}, {"maxResourceBufferSize", 8 << 20}},
      nullptr);
  channel_->Call("Log.enable", Json::object(),
                 [weak](const ToolsAnswer& answer) {
                   const auto alive = weak.lock();
                   if (!alive || alive->state_ != State::kStarting) {
                     return;
                   }
                   if (answer.state == ToolsAnswer::State::kDone) {
                     alive->AskForObjects();
                   } else {
                     alive->Settle(State::kOff);
                   }
                 });
}

void PageListening::OnEvent(const std::string& method, const Json& parameters) {
  if (state_ == State::kStarting) {
    held_.emplace_back(method, parameters);
    return;
  }
  const bool is_new_page = IsMainFrameNavigated(method, parameters);
  if (state_ == State::kBroken && is_new_page) {
    state_ = State::kOff;
  }
  if (state_ == State::kOn || is_new_page) {
    hear_({method, parameters});
  }
}

void PageListening::OnToolsEnded() {
  if (state_ != State::kOff) {
    PassOn();
    Settle(State::kBroken);
  }
}

void PageListening::AskForObjects() {
  size_t left = kMostObjects;
  for (size_t i = 0; i < held_.size(); ++i) {
    const auto& [method, parameters] = held_[i];
    if (method != "Runtime.consoleAPICalled" || !parameters.contains("args") ||
        !parameters["args"].is_array()) {
      continue;
    }
    const Json& arguments = parameters["args"];
    for (size_t j = 0; j < arguments.size() && left > 0; ++j) {
      if (!LacksContent(arguments[j])) {
        continue;
      }
      --left;
      ++asked_;
      channel_->Call(
          "Runtime.callFunctionOn",
          {{"objectId", arguments[j]["objectId"]},
           {"functionDeclaration", "function() { return this; }"},
           {"generatePreview", true},
           {"silent", true},
           {"objectGroup", kOldObjects}},
          [weak = weak_from_this(), i, j](const ToolsAnswer& answer) {
            const auto alive = weak.lock();
            if (!alive || alive->state_ != State::kStarting) {
              return;
            }
            const Json::json_pointer preview("/result/preview");
            if (answer.result.contains(preview)) {
              alive->held_[i].second["args"][j]["preview"] =
                  answer.result[preview];
            }
            if (--alive->asked_ == 0) {
              alive->PassOn();
              alive->Settle(State::kOn);
            }
          });
    }
  }
  if (asked_ == 0) {
    PassOn();
    Settle(State::kOn);
  } else {
    channel_->Call("Runtime.releaseObjectGroup", {{"objectGroup", kOldObjects}},
                   nullptr);
  }
}

void PageListening::PassOn() {
  for (const Event& event : std::exchange(held_, {})) {
    hear_(event);
  }
}

void PageListening::Settle(State state) {
  state_ = state;
  held_.clear();
  asked_ = 0;
  for (const auto& done : std::exchange(waiting_, {})) {
    done();
  }
}

}  // namespace t1000
