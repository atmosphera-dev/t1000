// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/listening.h"

#include <cstddef>
#include <iterator>
#include <utility>

#include "devtools/fields.h"

namespace t1000 {
namespace {

constexpr const char* kOldObjects = "t1000-old";  // Their group.

bool IsMainFrameNavigated(const std::string& method, const Json& parameters) {
  return method == "Page.frameNavigated" &&
         !ObjectOf(parameters, "frame").contains("parentId");
}

// Whether |value| is an object of which only the name is known.
bool LacksContent(const Json& value) {
  return TextOf(value, "type") == "object" &&
         !TextOf(value, "objectId").empty() && !value.contains("preview") &&
         TextOf(value, "subtype") != "error";
}

}  // namespace

PageListening::PageListening(std::function<void(const std::string&)> start,
                             std::function<void(const Event&)> hear,
                             std::function<void(uint64_t)> lose,
                             size_t most_bytes)
    : start_(std::move(start)),
      hear_(std::move(hear)),
      lose_(std::move(lose)),
      most_bytes_(most_bytes) {}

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
  channel_->Call(
      "Page.getFrameTree", Json::object(), [weak](const ToolsAnswer& answer) {
        if (const auto alive = weak.lock()) {
          alive->main_frame_ =
              AsText(Inside(answer.result, {"frameTree", "frame", "id"}));
          alive->start_(alive->main_frame_);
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
                     // What came until now is true all the same. If the tools
                     // have ended, see OnToolsEnded().
                     alive->PassOn();
                     alive->Settle(answer.state == ToolsAnswer::State::kEnded
                                       ? State::kBroken
                                       : State::kOff);
                   }
                 });
}

void PageListening::OnEvent(const std::string& method, const Json& parameters) {
  if (state_ == State::kStarting) {
    return Hold({method, parameters});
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

void PageListening::Hold(Event event) {
  const size_t bytes = event.first.size() + ToText(event.second).size();
  held_[++last_held_] = {std::move(event), bytes, 0};
  held_bytes_ += bytes;
  auto oldest = held_.begin();
  while (held_bytes_ > most_bytes_ && std::next(oldest) != held_.end()) {
    if (TellsOfNewPage(oldest->second.event)) {
      ++oldest;
      continue;
    }
    held_bytes_ -= oldest->second.bytes;
    const uint64_t lost = oldest->second.lost + 1;
    oldest = held_.erase(oldest);
    oldest->second.lost += lost;
  }
}

// Without these, what comes after them would count for the page before.
bool PageListening::TellsOfNewPage(const Event& event) const {
  const auto& [method, parameters] = event;
  const Json& data = Inside(parameters, {"context", "auxData"});
  return IsMainFrameNavigated(method, parameters) ||
         (method == "Runtime.executionContextCreated" &&
          FlagOf(data, "isDefault") &&
          (main_frame_.empty() || TextOf(data, "frameId") == main_frame_));
}

void PageListening::AskForObjects() {
  size_t left = kMostObjects;
  for (const auto& [number, held] : held_) {
    if (held.event.first != "Runtime.consoleAPICalled") {
      continue;
    }
    const Json& arguments = ListOf(held.event.second, "args");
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
          [weak = weak_from_this(), number, j](const ToolsAnswer& answer) {
            const auto alive = weak.lock();
            if (!alive || alive->state_ != State::kStarting) {
              return;
            }
            const Json& preview = Inside(answer.result, {"result", "preview"});
            const auto found = alive->held_.find(number);
            if (found != alive->held_.end() && !preview.is_null()) {
              found->second.event.second["args"][j]["preview"] = preview;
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
  held_bytes_ = 0;
  for (const auto& [number, held] : std::exchange(held_, {})) {
    if (held.lost > 0) {
      lose_(held.lost);
    }
    hear_(held.event);
  }
}

void PageListening::Settle(State state) {
  state_ = state;
  held_.clear();
  held_bytes_ = 0;
  asked_ = 0;
  for (const auto& done : std::exchange(waiting_, {})) {
    done();
  }
}

}  // namespace t1000
