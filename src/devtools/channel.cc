// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/channel.h"

#include <utility>
#include <vector>

namespace t1000 {
namespace {

// The answer in |message|, which has an ID.
ToolsAnswer ReadAnswer(const Json& message) {
  ToolsAnswer answer;
  if (const auto error = message.find("error"); error != message.end()) {
    answer.state = ToolsAnswer::State::kRefused;
    const auto text =
        error->is_object() ? error->find("message") : error->end();
    if (error->is_object() && text != error->end() && text->is_string()) {
      answer.error = *text;
    }
  } else if (const auto result = message.find("result");
             result != message.end() && result->is_object()) {
    answer.result = *result;
  }
  return answer;
}

}  // namespace

ToolsChannel::ToolsChannel(std::shared_ptr<TaskQueue> core, Send send)
    : core_(std::move(core)), send_(std::move(send)) {}

std::shared_ptr<ToolsChannel> ToolsChannel::Create(
    std::shared_ptr<TaskQueue> core,
    Send send,
    size_t most_waiting_bytes) {
  std::shared_ptr<ToolsChannel> channel(
      new ToolsChannel(std::move(core), std::move(send)));
  channel->inbox_ = std::make_shared<ToolsInbox>(
      [queue = channel->core_, weak = std::weak_ptr(channel)] {
        queue->Post([weak] {
          if (const auto alive = weak.lock()) {
            alive->Drain();
          }
        });
      },
      most_waiting_bytes);
  return channel;
}

ToolsCommandId ToolsChannel::Call(const std::string& method,
                                  Json parameters,
                                  Done done) {
  const ToolsCommandId id = ++last_command_;
  const Json command{
      {"id", id}, {"method", method}, {"params", std::move(parameters)}};
  waiting_[id] = std::move(done);
  const bool was_over = ended_;
  if (was_over || !send_(ToText(command))) {
    core_->Post([self = shared_from_this(), id, was_over] {
      self->GiveUp(id, was_over ? ToolsAnswer::State::kEnded
                                : ToolsAnswer::State::kNotSent);
    });
  }
  return id;
}

void ToolsChannel::GiveUp(ToolsCommandId command, ToolsAnswer::State state) {
  const auto found = waiting_.extract(command);
  if (!found.empty() && found.mapped()) {
    found.mapped()({state, Json::object(), ""});
  }
}

void ToolsChannel::Forget(ToolsCommandId command) {
  waiting_.erase(command);
}

ToolsListenerId ToolsChannel::Listen(ToolsListener listener) {
  listeners_[++last_listener_] = std::move(listener);
  return last_listener_;
}

void ToolsChannel::StopListening(ToolsListenerId listener) {
  listeners_.erase(listener);
}

void ToolsChannel::End() {
  if (std::exchange(ended_, true)) {
    return;
  }
  send_ = nullptr;
  core_->Post([self = shared_from_this()] {
    // One may forget another, or call again. The latter gets its own answer.
    std::vector<ToolsCommandId> ids;
    ids.reserve(self->waiting_.size());
    for (const auto& [id, done] : self->waiting_) {
      ids.push_back(id);
    }
    for (const ToolsCommandId id : ids) {
      self->GiveUp(id, ToolsAnswer::State::kEnded);
    }
    self->Tell([](const ToolsListener& listener) {
      if (listener.ended) {
        listener.ended();
      }
    });
    self->listeners_.clear();
  });
}

void ToolsChannel::Drain() {
  const ToolsInbox::News news = inbox_->Take();
  if (news.lost > 0 && !ended_) {
    Tell([&](const ToolsListener& listener) {
      if (listener.lost) {
        listener.lost(news.lost);
      }
    });
  }
  for (const Json& message : news.messages) {
    if (ended_) {
      return;
    }
    heard_ = true;
    Hear(message);
  }
  if (news.ended) {
    End();
  }
}

void ToolsChannel::Hear(const Json& message) {
  if (const auto id = message.find("id"); id != message.end()) {
    const auto asked = id->is_number_integer()
                           ? waiting_.extract(id->get<ToolsCommandId>())
                           : decltype(waiting_)::node_type();
    if (!asked.empty() && asked.mapped()) {
      asked.mapped()(ReadAnswer(message));
    }
    return;
  }
  const auto method = message.find("method");
  if (method == message.end() || !method->is_string()) {
    return;
  }
  const auto parameters = message.find("params");
  const Json none = Json::object();
  Tell([&, name = method->get<std::string>()](const ToolsListener& listener) {
    if (listener.event) {
      listener.event(name, parameters == message.end() ? none : *parameters);
    }
  });
}

void ToolsChannel::Tell(const std::function<void(const ToolsListener&)>& tell) {
  std::vector<ToolsListenerId> ids;
  ids.reserve(listeners_.size());
  for (const auto& [id, listener] : listeners_) {
    ids.push_back(id);
  }
  for (const ToolsListenerId id : ids) {
    if (const auto found = listeners_.find(id); found != listeners_.end()) {
      // A copy, because the listener may leave during the call.
      const ToolsListener listener = found->second;
      tell(listener);
    }
  }
}

}  // namespace t1000
