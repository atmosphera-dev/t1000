// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_ARRIVALS_H_
#define T1000_DEVTOOLS_ARRIVALS_H_

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "commands/json.h"
#include "devtools/channel.h"
#include "devtools/element.h"
#include "engine/input.h"
#include "input/gestures.h"

namespace t1000 {

// Tells whether a page has got the input that was sent to it. The engine takes
// input before the page does, and brings scripts and what is done to elements
// to the page on ways of their own, where these can overtake keys and clicks.
//
// Listeners count the keys, buttons, texts and steps that arrive. They are in a
// world of their own, so the page cannot find them. They do not reach into
// frames of another origin, and a page may keep an event from them; so whoever
// waits must be ready to go on after a while.
//
// They also tell what a click has hit.
//
// The other way round it is simpler: a script gets there after what was done to
// an element before.
//
// Belongs to one channel. Used on the core thread only. Functions given to it
// run in tasks of their own.
class InputArrivals final : public std::enable_shared_from_this<InputArrivals> {
 public:
  // Down and up of keys, down and up of buttons, texts, steps of the pointer.
  using Counts = std::array<int, 6>;
  // What to count it as, or nothing: a pointer that is put somewhere and the
  // wheel are not waited for.
  static std::optional<size_t> KindOf(const Input& input);

  explicit InputArrivals(std::shared_ptr<ToolsChannel> channel);
  InputArrivals(const InputArrivals&) = delete;
  InputArrivals& operator=(const InputArrivals&) = delete;

  // Starts to count what arrives in |document|, if it does not do so yet, and
  // calls |ready| when it does or it turns out that it cannot. False if there
  // is nothing to wait for.
  bool Watch(uint64_t document, std::function<void()> ready);
  // Nobody waits for Watch() any more, also not the next time.
  void GiveUpWatching();

  // What the engine gets, and what it said to that.
  void Sent(uint64_t number, uint64_t document, const Input& input);
  void Receipt(uint64_t number, bool accepted);

  // Calls |done| when everything that the engine accepted is there, or it is
  // no use to wait any longer. False if nothing is missing.
  bool WhenThere(std::function<void()> done);
  // The same for what was done to elements, in any page.
  bool WhenActionsAreDone(std::function<void()> done);
  // Calls |done| once the page has dealt with all of that, and everything that
  // came of it at once has been told. With false if there is nobody any more
  // who could say so.
  void WhenDealtWith(std::function<void(bool has_dealt)> done);

  // From now on the page notes what the mouse hits, compared with the element
  // at |path|, under this |number|, but not more than so many |presses| of a
  // button. Calls |done| when it does so, or cannot. False if nobody is
  // listening there.
  bool Aim(uint64_t number,
           ElementPath path,
           int presses,
           std::function<void(bool)> done);
  // Calls |done| with what the page has noted, or nothing if it does not
  // answer or is no longer there.
  void AskForHits(uint64_t number,
                  std::function<void(std::optional<ClickHits>)> done);

 private:
  enum class State { kNothing, kAsking, kWatching, kUseless };

  void RunEmptyScript(std::function<void(bool has_answer)> done);
  void FindFrame();
  void MakeWorld();
  void Install(int context);
  void Settle(State state);
  // Calls |then| with the answer, unless the page has changed meanwhile.
  void Ask(const std::string& method,
           Json parameters,
           std::function<void(const ToolsAnswer&)> then);

  const std::shared_ptr<ToolsChannel> channel_;
  uint64_t document_ = 0;
  uint64_t round_ = 0;  // Grows with every document it watches.
  State state_ = State::kNothing;
  std::vector<std::function<void()>> watchers_;
  std::string frame_;  // The main one. It stays when the page changes.
  int context_ = 0;
  std::map<uint64_t, size_t> sent_;  // Kinds of those without a receipt.
  Counts expected_{};
  // Of those, what the engine accepted after the latest WhenThere().
  Counts since_{};
  bool is_missing_ = false;
  // The pointer has moved, and no button came after that. A button gets there
  // after all steps before it, so then nobody has to wait for these. That is
  // good, since some may have gone to a frame where they are not seen.
  bool ends_with_move_ = false;
  std::set<uint64_t> actions_;  // Those without a receipt.
  bool has_acted_ = false;      // Since the latest WhenActionsAreDone().
  using Wait = std::vector<std::function<void()>>;
  // Null when they are over.
  std::shared_ptr<Wait> latest_wait_;
  std::shared_ptr<Wait> latest_script_;  // That tells of an action.
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_ARRIVALS_H_
