// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/listening.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <iterator>
#include <utility>

#include "devtools/fields.h"

namespace t1000 {
namespace {

constexpr const char* kOldObjects = "t1000-old";  // Their group.

bool IsMainFrameNavigated(const ToolsEvent& event) {
  return event.method == "Page.frameNavigated" &&
         !ObjectOf(event.parameters, "frame").contains("parentId");
}

// Since 1970.
double NowMs() {
  return std::chrono::duration<double, std::milli>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

// Whether |value| is an object of which only the name is known.
bool LacksContent(const Json& value) {
  return TextOf(value, "type") == "object" &&
         !TextOf(value, "objectId").empty() && !value.contains("preview") &&
         TextOf(value, "subtype") != "error";
}

}  // namespace

PageListening::PageListening(Surroundings surroundings, size_t most_bytes)
    : surroundings_(std::move(surroundings)), most_bytes_(most_bytes) {}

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
          alive->surroundings_.start(alive->main_frame_);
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

void PageListening::OnEvent(ToolsEvent event) {
  last_heard_ms_ = NowMs();
  if (state_ == State::kStarting) {
    return Hold(std::move(event));
  }
  const bool is_new_page = IsMainFrameNavigated(event);
  if (state_ == State::kBroken && is_new_page) {
    state_ = State::kOff;
  }
  if (state_ == State::kOn || is_new_page) {
    surroundings_.hear(event);
  }
}

void PageListening::OnToolsEnded() {
  if (state_ != State::kOff) {
    PassOn();
    Settle(State::kBroken);
  }
}

void PageListening::Hold(ToolsEvent event) {
  const size_t bytes = event.method.size() + ToText(event.parameters).size();
  held_[++last_held_] = {std::move(event), bytes, 0};
  held_bytes_ += bytes;
  auto oldest = held_.begin();
  while (held_bytes_ > most_bytes_ && std::next(oldest) != held_.end()) {
    if (TellsOfNewPage(oldest->second.event)) {
      ++oldest;
      continue;
    }
    held_bytes_ -= oldest->second.bytes;
    const uint64_t lost =
        oldest->second.lost + (oldest->second.event.is_private ? 0 : 1);
    oldest = held_.erase(oldest);
    oldest->second.lost += lost;
  }
}

// Without these, what comes after them would count for the page before.
bool PageListening::TellsOfNewPage(const ToolsEvent& event) const {
  const Json& data = Inside(event.parameters, {"context", "auxData"});
  return IsMainFrameNavigated(event) ||
         (event.method == "Runtime.executionContextCreated" &&
          FlagOf(data, "isDefault") &&
          (main_frame_.empty() || TextOf(data, "frameId") == main_frame_));
}

void PageListening::TakePreview(ToolsEvent& event,
                                size_t place,
                                const Json& preview) const {
  Json& argument = event.parameters["args"][place];
  if (surroundings_.had_blindfold_since(
          NumberOf(event.parameters, "timestamp"))) {
    argument = {{"type", "object"}};
  } else if (!preview.is_null()) {
    argument["preview"] = preview;
  }
}

void PageListening::AskForObjects() {
  size_t left = kMostObjects;
  for (auto& [number, held] : held_) {
    if (held.event.method != "Runtime.consoleAPICalled") {
      continue;
    }
    const bool is_too_old = surroundings_.had_blindfold_since(
        NumberOf(held.event.parameters, "timestamp"));
    const Json& arguments = ListOf(held.event.parameters, "args");
    for (size_t j = 0; j < arguments.size(); ++j) {
      if (!LacksContent(arguments[j])) {
        continue;
      }
      if (is_too_old) {
        TakePreview(held.event, j, Json());
        continue;
      }
      if (left == 0) {
        break;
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
            if (found != alive->held_.end()) {
              alive->TakePreview(found->second.event, j, preview);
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
      surroundings_.lose(held.lost);
    }
    surroundings_.hear(held.event);
  }
}

void PageListening::Settle(State state) {
  const bool was_on = state_ == State::kOn;
  state_ = state;
  held_.clear();
  held_bytes_ = 0;
  asked_ = 0;
  if (state != State::kStarting && surroundings_.changed) {
    const double now_ms = NowMs();
    surroundings_.changed(state == State::kOn,
                          was_on ? std::min(last_heard_ms_, now_ms) : now_ms);
    last_heard_ms_ = now_ms;
  }
  for (const auto& done : std::exchange(waiting_, {})) {
    done();
  }
}

}  // namespace t1000
