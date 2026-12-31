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
#include <vector>

#include "commands/json.h"
#include "devtools/channel.h"
#include "devtools/tools_event.h"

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
  // The most old objects to ask for.
  static constexpr size_t kMostObjects = 200;

  struct Surroundings {
    // Hears the ID of the main frame before all else.
    std::function<void(const std::string& main_frame)> start;
    // Gets every event of the tools in the order in which things have happened.
    std::function<void(const ToolsEvent&)> hear;
    // Hears in between how many events were dropped, except private ones.
    std::function<void(uint64_t count)> lose;
    // Whether there has been a blindfold since this time, in milliseconds since
    // 1970, but not then. The browser shows an old object as it is now, with
    // what a person has put into it meanwhile. So nobody looks into it.
    std::function<bool(double time_ms)> had_blindfold_since;
    // Hears whenever it begins to listen, and when it stops or could not begin.
    // If it stops, something may be missing from |since_ms| on, in milliseconds
    // since 1970: the last time that it heard anything. The browser says
    // nothing while it works on the message that is too long.
    std::function<void(bool is_on, double since_ms)> changed;
  };

  // While it starts, |most_bytes| of the events may wait. If there are more,
  // the oldest go, but not those that tell of a new page.
  explicit PageListening(Surroundings surroundings,
                         size_t most_bytes = ToolsChannel::kMostWaitingBytes);
  PageListening(const PageListening&) = delete;
  PageListening& operator=(const PageListening&) = delete;

  // Calls |done| when it listens, or cannot.
  void Start(const std::shared_ptr<ToolsChannel>& channel,
             std::function<void()> done);
  // All events of the tools go through here.
  void OnEvent(ToolsEvent event);
  // The tools have ended, because of something the page has said. It would end
  // new ones as well, so it does not listen again before the next page.
  void OnToolsEnded();

  bool has_stopped() const { return state_ == State::kBroken; }
  bool is_on() const { return state_ == State::kOn; }
  // Whether it has turned on parts of the tools, or is about to.
  bool uses_tools() const {
    return state_ == State::kOn || state_ == State::kStarting;
  }

 private:
  enum class State { kOff, kStarting, kOn, kBroken };

  struct Held {
    ToolsEvent event;
    size_t bytes = 0;
    uint64_t lost = 0;  // See Surroundings::lose. Right before this one.
  };

  void Hold(ToolsEvent event);
  bool TellsOfNewPage(const ToolsEvent& event) const;
  // Asks for what is missing in the events that are held.
  void AskForObjects();
  // Of argument number |place| of a message in |event|, or of one that nobody
  // may look into any more.
  void TakePreview(ToolsEvent& event, size_t place, const Json& preview) const;
  void PassOn();
  void Settle(State state);

  const Surroundings surroundings_;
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
  double last_heard_ms_ = 0;
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_LISTENING_H_
