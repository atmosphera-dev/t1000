// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/private_history.h"

#include <utility>

namespace t1000 {

std::optional<Json> StepsIn(const ToolsAnswer& answer) {
  if (answer.state != ToolsAnswer::State::kDone || !answer.result.is_object()) {
    return std::nullopt;
  }
  const auto entries = answer.result.find("entries");
  const auto current = answer.result.find("currentIndex");
  if (entries == answer.result.end() || !entries->is_array() ||
      current == answer.result.end()) {
    return std::nullopt;
  }
  Json pages = Json::array();
  for (const Json& entry : *entries) {
    if (!entry.is_object() || !entry.contains("id") || !entry.contains("url")) {
      return std::nullopt;
    }
    pages.push_back({entry["id"], entry["url"]});
  }
  return Json{{"at", *current}, {"pages", std::move(pages)}};
}

bool HasOnePageAtMost(const Json& steps) {
  return steps["pages"].size() <= 1;
}

std::shared_ptr<PrivateHistory> PrivateHistory::Create() {
  return std::shared_ptr<PrivateHistory>(new PrivateHistory());
}

void PrivateHistory::Begin(const std::shared_ptr<ToolsChannel>& tools) {
  ++last_try_;  // An answer that is on its way says nothing about this one.
  if (is_private_) {
    return Change();  // Something from the blindfold before may be left.
  }
  is_private_ = true;
  before_.reset();
  tools->Call("Page.getNavigationHistory", Json::object(),
              [weak = weak_from_this(),
               blindfold = ++blindfolds_](const ToolsAnswer& answer) {
                const auto self = weak.lock();
                if (self && self->blindfolds_ == blindfold) {
                  self->before_ = StepsIn(answer);
                }
              });
}

void PrivateHistory::Change() {
  is_private_ = true;
  has_changed_ = true;
}

void PrivateHistory::Forget() {
  ++blindfolds_;
  ++last_try_;
  is_private_ = false;
  has_changed_ = false;
  before_.reset();
}

void PrivateHistory::Clear(const std::shared_ptr<ToolsChannel>& tools,
                           Stage stage,
                           Done done) {
  const bool clears = has_changed_;
  if (clears) {
    // It fails while the tab is on its way to a page in its history. What
    // counts is what the history is like afterwards.
    tools->Call("Page.resetNavigationHistory", Json::object(), nullptr);
  }
  tools->Call("Page.getNavigationHistory", Json::object(),
              [weak = weak_from_this(), number = ++last_try_,
               channel = std::weak_ptr(tools), clears, stage,
               done = std::move(done)](const ToolsAnswer& answer) {
                const auto self = weak.lock();
                const std::optional<Json> now = StepsIn(answer);
                if (!self || self->last_try_ != number || !now) {
                  return;
                }
                if (!clears && (self->has_changed_ || now != self->before_)) {
                  self->has_changed_ = true;
                  if (const auto same = channel.lock()) {
                    self->Clear(same, stage, done);
                  }
                  return;
                }
                const bool is_clean =
                    clears ? stage == Stage::kOver && HasOnePageAtMost(*now)
                           : stage != Stage::kBehind;
                if (is_clean) {
                  self->Forget();
                  done();
                }
              });
}

}  // namespace t1000
