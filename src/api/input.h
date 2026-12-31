// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_INPUT_H_
#define T1000_API_INPUT_H_

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "api/packet.h"
#include "api/pictures.h"
#include "commands/command.h"
#include "commands/json.h"
#include "commands/session_services.h"
#include "core/task_queue.h"
#include "input/tab_input.h"
#include "session/caller.h"

namespace t1000 {

// A person's input to a tab, as docs/PUBLIC-API.md describes it.

struct PasteText {
  std::string text;
};
// A turn of the wheel, in CSS pixels. Many of them are small.
struct ScrollBy {
  ViewPoint point;
  double right = 0;
  double down = 0;
};
// Held on some keyboards for more characters, which then come as they are.
struct AltGraph {
  bool down = true;
};
// A key that nobody can press, so there is nothing to do.
struct NoInput {};
using LiveAction =
    std::variant<TabInput, PasteText, ScrollBy, AltGraph, NoInput>;

// The size of a picture that was sent, by its number, or nothing.
using FindPicture = std::function<std::optional<PictureSize>(uint64_t number)>;

// Reads the parameters of an "input." method.
std::variant<LiveAction, CommandError> ReadLiveInput(std::string_view method,
                                                     const Json& parameters,
                                                     const FindPicture& find);

// Whether a person misses this input if its page is gone. Not a move, and not
// the release of a key: that has done what it does when it went down. Only
// Space presses a button when it goes up.
bool IsMissed(const LiveAction& action);

// Tells a client that |lost| messages for |subscription| came to nothing.
ApiMessage InputFailed(uint64_t subscription,
                       const CommandError& error,
                       int lost);

// Puts the single steps of a person together to what an agent can use: a click,
// a drag, a text.
class InputNotes {
 public:
  // |kind| is an event like "input.click".
  using Write = std::function<void(uint64_t period,
                                   const std::string& tab,
                                   const std::string& kind,
                                   std::map<std::string, std::string> details)>;

  explicit InputNotes(Write write) : write_(std::move(write)) {}

  // Something has got through to |tab| that was sent in |period| (see Sharing).
  // A click or a drag belongs to the one in which the button went down, as it
  // tells where that was.
  void Add(uint64_t period, const std::string& tab, const LiveAction& action);
  // Nothing is held any more, although nobody has let go of it.
  void LetGo();
  // Writes what may still go on.
  void Flush();

 private:
  void AddPointer(const HoldButton& button);
  void AddWheel(const TurnWheel& wheel);
  void AddKey(const KeyEvent& key);
  void AddText(const std::string& text);
  // Goes on with |kind|, or starts it.
  void Begin(const std::string& kind);
  // What is held in |tab_|.
  std::string Held() const;

  struct Press {
    uint64_t period = 0;
    ViewPoint point;
  };

  const Write write_;
  uint64_t period_ = 0;
  std::string tab_;
  std::string kind_;  // "" if there is nothing to write.
  std::map<std::string, std::string> details_;
  int64_t right_ = 0;  // Of a wheel.
  int64_t down_ = 0;
  int times_ = 0;  // Of a key.
  // These by tab.
  std::map<std::string, std::set<std::string>> held_;
  std::map<std::pair<std::string, MouseButton>, Press> pressed_;
};

// The input of one person to one session, in the order it came. One thing is
// under way at a time; moves and turns of the wheel that wait become one.
// Commands of the client can wait in the same line. They and another paste also
// wait until the page has got the text of a paste, which it reads only after
// it has got the keys: both can change the clipboard. Used on the core thread
// only.
class LiveInput : public std::enable_shared_from_this<LiveInput> {
 public:
  LiveInput(const SessionServices& services,
            const Caller& caller,
            const std::string& session,
            std::function<void(ApiMessage)> send);
  LiveInput(const LiveInput&) = delete;
  LiveInput& operator=(const LiveInput&) = delete;

  // |done| is empty if the client wants no answer. |document| is the page that
  // the person saw, for an action with a place on it.
  void Add(uint64_t subscription,
           const std::string& tab,
           LiveAction action,
           CommandDone done,
           std::optional<uint64_t> document = std::nullopt);
  // Calls |task| when everything before it is over. If some of that fails, and
  // |refused| is not empty, it calls that with the reason instead.
  void AddTask(std::function<void()> task, CommandDone refused = nullptr);
  bool IsIdle() const { return !busy_ && waiting_.empty(); }

  void FlushNotes();
  // The page in |tab| has read what is in the clipboard.
  void ClipboardRead(const std::string& tab);
  // Lets go of what is held, when everything before it is over.
  void LetGoInOrder();
  // Runs all tasks that wait, now. For the end.
  void RunTasks();

 private:
  struct Item {
    uint64_t subscription = 0;
    std::string tab;
    LiveAction action;
    CommandDone done;  // For a task: |refused| of AddTask().
    std::optional<uint64_t> document;
    std::function<void()> task;  // Instead of all the others.
    int messages = 1;
    // Of the session when this came, see Sharing. If somebody else ends that
    // before the page has got this, it does not get it any more.
    uint64_t period = 0;
  };

  void Advance();
  void RunInLine(const std::function<void()>& task);
  // Whether |item| has to wait until the page has the text of a paste.
  static bool WaitsForClipboard(const Item& item);
  // Nobody needs the text of paste number |paste| any more.
  void EndPaste(uint64_t paste);
  // Ends the one under way after this time, if it is still true by then that
  // the page has read it, or that it has not.
  void EndPasteIn(TaskQueue::Duration time, bool was_read);
  void Start(Item item);
  // Why input that came in |period| must not get to the page now, or nothing.
  std::optional<InputError> WhyNotNow(uint64_t period) const;
  void Send(const Item& item,
            const std::function<void(const InputResult&)>& done);
  void Done(const Item& item, const InputResult& result);
  void Fail(const Item& item, const CommandResult& problem, bool drops_others);
  // Takes the tasks out of the line that only make sense after success.
  void RefuseTasks(const CommandResult& problem);
  // What the client holds in one tab.
  struct Held {
    // Keys by their native code, and buttons. Until their release has got
    // through.
    std::map<int, KeyInput> keys;
    std::set<MouseButton> buttons;
    bool alt_graph = false;
    // What a wheel has turned there besides whole pixels, on this page.
    std::optional<uint64_t> rest_document;
    double rest_right = 0;
    double rest_down = 0;
  };

  // Knows about keys that only the ones held before in |tab| give their
  // meaning.
  LiveAction Resolve(const Item& item);
  // A key or a button is up again.
  void Released(const std::string& tab, const LiveAction& action);
  // Lets go of everything in all tabs.
  void LetGo();
  // The same if the person has given control since something was held: the page
  // was told then that it is up, and what they let go of while they only
  // watched has not come here.
  void LetGoOfEarlierTurn();

  const SessionServices services_;
  const Caller caller_;
  const std::string session_;
  const std::function<void(ApiMessage)> send_;
  std::deque<Item> waiting_;
  bool busy_ = false;
  std::string pasting_in_;  // The tab that may not have the text yet, or "".
  uint64_t pastes_ = 0;
  bool paste_was_read_ = false;
  bool advancing_ = false;
  std::map<std::string, Held> held_;  // By tab.
  // The one that |held_| is from.
  std::shared_ptr<const Sharing::ControlRecord> turn_;
  InputNotes notes_;
  uint64_t notes_added_ = 0;
};

}  // namespace t1000

#endif  // T1000_API_INPUT_H_
