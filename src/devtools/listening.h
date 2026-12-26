// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_LISTENING_H_
#define T1000_DEVTOOLS_LISTENING_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "commands/json.h"
#include "devtools/channel.h"

namespace t1000 {

// Turns on the parts of a tab's developer tools that tell what its pages say.
// They cost time in a page that says a lot, so they start when somebody asks
// for the first time. The browser then hands over what it has kept since the
// page has loaded, but of the objects in it only what they are called. So this
// asks for the rest first.
//
// Used on the core thread only.
class PageListening final : public std::enable_shared_from_this<PageListening> {
 public:
  using Event = std::pair<std::string, Json>;  // Method and parameters.
  // The most old objects to ask for.
  static constexpr size_t kMostObjects = 200;

  // |hear| gets every event of the tools in the order in which things have
  // happened, |start| before that the ID of the main frame. While it starts,
  // |most_bytes| of them may wait. If there are more, the oldest go, but not
  // those that tell of a new page; |lose| hears in between how many.
  PageListening(std::function<void(const std::string& main_frame)> start,
                std::function<void(const Event&)> hear,
                std::function<void(uint64_t count)> lose,
                size_t most_bytes = ToolsChannel::kMostWaitingBytes);
  PageListening(const PageListening&) = delete;
  PageListening& operator=(const PageListening&) = delete;

  // Calls |done| when it listens, or cannot.
  void Start(const std::shared_ptr<ToolsChannel>& channel,
             std::function<void()> done);
  // All events of the tools go through here.
  void OnEvent(const std::string& method, const Json& parameters);
  // The tools have ended, because of something the page has said. It would end
  // new ones as well, so it does not listen again before the next page.
  void OnToolsEnded();

  bool has_stopped() const { return state_ == State::kBroken; }
  bool is_on() const { return state_ == State::kOn; }

 private:
  enum class State { kOff, kStarting, kOn, kBroken };

  struct Held {
    Event event;
    size_t bytes = 0;
    uint64_t lost = 0;  // Events that were dropped right before this one.
  };

  void Hold(Event event);
  bool TellsOfNewPage(const Event& event) const;
  // Asks for what is missing in the events that are held.
  void AskForObjects();
  void PassOn();
  void Settle(State state);

  const std::function<void(const std::string&)> start_;
  const std::function<void(const Event&)> hear_;
  const std::function<void(uint64_t)> lose_;
  const size_t most_bytes_;
  std::shared_ptr<ToolsChannel> channel_;
  State state_ = State::kOff;
  std::vector<std::function<void()>> waiting_;
  std::string main_frame_;
  // While it starts, in their order.
  std::map<uint64_t, Held> held_;
  uint64_t last_held_ = 0;
  size_t held_bytes_ = 0;
  int asked_ = 0;  // Objects without an answer.
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_LISTENING_H_
