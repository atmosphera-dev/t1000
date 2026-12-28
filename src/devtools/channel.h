// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_CHANNEL_H_
#define T1000_DEVTOOLS_CHANNEL_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>

#include "commands/json.h"
#include "core/task_queue.h"
#include "devtools/inbox.h"
#include "engine/engine.h"

namespace t1000 {

struct ToolsAnswer {
  enum class State {
    kDone,
    kRefused,  // |error| says why.
    kNotSent,  // The engine did not take it: its tools are not open.
    kEnded,    // The channel ended before there was an answer.
  };
  State state = State::kDone;
  Json result = Json::object();  // Of a command that was done.
  std::string error;
};

// What one listener is told. Each function may be missing.
struct ToolsListener {
  std::function<void(const std::string& method, const Json& parameters)> event;
  // So many events were dropped, because they came faster than they were read.
  std::function<void(uint64_t count)> lost;
  std::function<void()> ended;  // The last one.
};

// The world of T1000's own scripts in a page. They share the page's elements,
// but neither sees what the other has made.
inline constexpr const char* kToolsWorld = "t1000";

using ToolsListenerId = uint64_t;
using ToolsCommandId = int;

// Talks to the developer tools of one view: gives commands their numbers and
// each answer to whoever asked, and tells listeners the events. It ends with
// the view, or before that if the engine's part breaks; then the view can get
// a new one.
//
// Used on the core thread only. Functions given to it run in tasks of their
// own there, in the order of the messages. If one of them throws because of a
// message, the channel ends.
class ToolsChannel final : public std::enable_shared_from_this<ToolsChannel> {
 public:
  using Send = std::function<bool(const std::string& message)>;
  using Done = std::function<void(const ToolsAnswer&)>;

  // About what 40,000 lines in the console take.
  static constexpr size_t kMostWaitingBytes = size_t{16} << 20;

  static std::shared_ptr<ToolsChannel> Create(
      std::shared_ptr<TaskQueue> core,
      Send send,
      size_t most_waiting_bytes = kMostWaitingBytes);
  ToolsChannel(const ToolsChannel&) = delete;
  ToolsChannel& operator=(const ToolsChannel&) = delete;

  // For the engine.
  const std::shared_ptr<ToolsInbox>& inbox() const { return inbox_; }

  // A page that is busy may never answer. All else gets an answer, also a
  // command that does not even leave.
  ToolsCommandId Call(const std::string& method, Json parameters, Done done);
  // Whoever asked does not want the answer any more.
  void Forget(ToolsCommandId command);

  // A name for the objects that one caller gets from the page and releases when
  // it is done.
  std::string NewObjectGroup() {
    return "t1000-" + std::to_string(++last_group_);
  }

  ToolsListenerId Listen(ToolsListener listener);
  void StopListening(ToolsListenerId listener);

  void End();
  bool has_ended() const { return ended_; }
  // Whether it has worked at all.
  bool has_heard() const { return heard_; }

 private:
  ToolsChannel(std::shared_ptr<TaskQueue> core, Send send);

  // Answers a command that will not get another answer.
  void GiveUp(ToolsCommandId command, ToolsAnswer::State state);
  void Drain();
  void Hear(const Json& message);
  // Lets listeners come and go meanwhile.
  void Tell(const std::function<void(const ToolsListener&)>& tell);

  const std::shared_ptr<TaskQueue> core_;
  Send send_;
  std::shared_ptr<ToolsInbox> inbox_;
  bool ended_ = false;
  bool heard_ = false;
  ToolsCommandId last_command_ = 0;
  uint64_t last_group_ = 0;
  std::map<ToolsCommandId, Done> waiting_;
  ToolsListenerId last_listener_ = 0;
  std::map<ToolsListenerId, ToolsListener> listeners_;
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_CHANNEL_H_
