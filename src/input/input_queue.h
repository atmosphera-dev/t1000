// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_INPUT_INPUT_QUEUE_H_
#define T1000_INPUT_INPUT_QUEUE_H_

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "core/task_queue.h"
#include "engine/engine.h"
#include "engine/input.h"
#include "input/gestures.h"
#include "input/pointer.h"

namespace t1000 {

enum class InputError {
  kUnknownTab,
  kNotReady,  // The tab is still opening.
  kClosed,    // The session or the tab was closed.
  // About an element:
  kUnknownReference,
  kStaleReference,  // The element is gone. Take a new snapshot.
  kNavigatedReference,
  kHistoryReference,
  kForwardReference,
  kReloadedReference,
  kUnsupported,    // It has no such action, or is disabled. |detail| says
                   // why, and what it can do instead.
  kUnknownOption,  // Of a list; |detail| has those there are.
  kNotOnScreen,    // It has no place where the pointer could go.
  kBadInput,       // There is no such key, or no such text.
  // Why it did not get through:
  kNoPicture,  // The page has not drawn anything in time. It cannot take input
               // before that.
  kPageChanged,  // The tab went to another page. What was sent before that,
                 // went to the old one.
  kRefused,      // By the engine; |detail| has its reason.
  kNoAnswer,     // From the engine, in time.
  kCallerGone,
  kExcluded,          // See InputQueue::Exclude().
  kNotInControl,      // A person who only watches. See Sharing.
  kBlindfoldChanged,  // It was meant for a time that is over. See Sharing.
  kDialogOpen,        // See InputQueue::Suspend().
};

// How far something has scrolled, in CSS pixels, as the page tells. Without
// those directions that nobody asked for, and without both if it does not tell.
struct ScrollReport {
  std::optional<int> right{};
  std::optional<int> down{};
  bool at_end = false;  // There is no more that way.
};

// Without an error, the browser has taken all of it. That does not mean that
// the page reacted.
struct InputResult {
  std::optional<InputError> error;
  std::string detail;
  // The rests of the hand, one after the other, but not those before a click.
  // See Rest.
  std::vector<TaskQueue::Duration> rests{};
  // Of an agent's click at an element, if the page tells.
  std::optional<ClickHits> hits{};
  // A dialog of the page has ended this before all of it was sent.
  bool cut_off = false;
  // The page had time to deal with this, but has not said that it did.
  bool is_unconfirmed = false;
  std::optional<ScrollReport> scrolled{};  // By "page.scroll".
};

// What one step of an operation comes to, each time it is asked:
struct SendIt {
  Input input;
  // For an element: the geometry its description belongs to. 0: the one in
  // force.
  uint64_t geometry = 0;
  bool more = false;  // Ask the same step again when this has been taken.
  // Called when the engine has taken it. Until then the same step may be asked
  // again, and has to give the same.
  std::function<void()> taken{};
};
struct NothingToDo {};
// Ask again when the page has changed; if it never does, this is the error.
struct AskAgain {
  InputError otherwise = InputError::kNoAnswer;
  // If not 0, the step is also asked again after this time, and |quiet| is
  // called before that. The time starts anew only if |restart|.
  TaskQueue::Duration pause{};
  bool restart = false;
  std::function<void()> quiet{};
};
using StepResult = std::variant<SendIt, NothingToDo, AskAgain, InputResult>;
using InputStep = std::function<StepResult()>;

std::vector<InputStep> MakeSteps(const std::vector<Input>& inputs);

// Why an operation must not go on, or nothing.
using InputCheck = std::function<std::optional<InputError>()>;

// |step|, but only while |check| has no objection, each time it is asked.
InputStep OnlyWhile(InputCheck check, InputStep step);

// The input of one session. Operations run one after the other, whoever sends
// them, so none of them gets into the middle of another one. Keys and buttons
// that an operation leaves held are remembered for their caller.
//
// Used on the core thread only. Completions are posted.
class InputQueue : public std::enable_shared_from_this<InputQueue> {
 public:
  using Done = std::function<void(const InputResult&)>;

  // The tabs of the session. All calls are for a view that has been added.
  class Host {
   public:
    virtual ~Host() = default;
    // The page in it, or 0.
    virtual uint64_t DocumentOf(EngineViewId view) = 0;
    // Grows whenever something about the view changes; see EngineViewStream.
    virtual uint64_t GeometryOf(EngineViewId view) = 0;
    virtual ViewSize SizeOf(EngineViewId view) = 0;
    // Call Drawn() once there is a picture of this page.
    virtual void AskForPicture(EngineViewId view, uint64_t document) = 0;
    // The number that Receipt() will have, or 0 if it was not taken.
    virtual uint64_t Send(EngineViewId view,
                          const std::string& caller,
                          uint64_t document,
                          uint64_t geometry,
                          const Input& input) = 0;
  };

  // |limit| is how long an operation may wait for the page or the engine
  // without getting any further.
  InputQueue(std::shared_ptr<TaskQueue> core,
             std::unique_ptr<Host> host,
             TaskQueue::Duration limit,
             const PointerOptions& pointer);
  InputQueue(const InputQueue&) = delete;
  InputQueue& operator=(const InputQueue&) = delete;

  // For Add() on this queue. Their way begins where the pointer is when it is
  // their turn.
  std::vector<InputStep> StepsFor(EngineViewId view, const Motions& motions);

  void Add(EngineViewId view,
           const std::string& caller,
           std::vector<InputStep> steps,
           Done done);

  // The caller went away: drops what it has not begun, and releases what it
  // holds.
  void ReleaseCaller(const std::string& caller);

  // From now on nothing gets through of the callers for whom |excluded| is
  // true. What they are waiting for ends at once with an error. What is already
  // running ends first, or half of it would stay in the page. Then what they
  // hold is released before any other operation begins. Null lets all in again.
  void Exclude(std::function<bool(const std::string& caller)> excluded);

  // The page in the view has opened a dialog, and takes nothing until that is
  // answered. What runs there ends without an error if any of it has been sent:
  // as far as anybody can tell, it has led to the dialog. All else for this
  // view ends as kDialogOpen until Resume(). Keys and buttons that are down go
  // up after that, whoever holds them. The other views go on.
  void Suspend(EngineViewId view);
  void Resume(EngineViewId view);

  // News:
  void Drawn(EngineViewId view, uint64_t document);
  // The view has another page, geometry or description.
  void Changed(EngineViewId view);
  void Receipt(EngineViewId view, uint64_t number, const std::string& outcome);

  // The view is gone.
  void EndView(EngineViewId view);
  // So is the session.
  void End();

 private:
  // A key or button that is down.
  struct Hold {
    EngineViewId view = 0;
    std::string caller;
    Input release;
    // One of our own operations is about to let go of it. Until the engine has
    // taken that, it is down.
    bool releasing = false;
  };

  struct Operation {
    uint64_t number = 0;
    EngineViewId view = 0;
    std::string caller;
    std::vector<InputStep> steps;
    Done done;  // Null for one of our own, which releases something.

    uint64_t document = 0;
    bool drawn = false;
    size_t next = 0;       // Of |steps|.
    uint64_t receipt = 0;  // The one it waits for.
    Input sent;
    bool has_sent = false;  // More than the focus, and it got through.
    uint64_t sent_geometry = 0;
    bool more = false;
    std::function<void()> taken;  // See SendIt.
    // What it sent did not get through, because the view had changed.
    bool outdated = false;
    bool news = false;  // Since then.
    InputError otherwise = InputError::kNoAnswer;
    std::string detail;  // The engine's last word.
    std::vector<TaskQueue::Duration> rests;
    // For what it pressed and still holds. If it is one of our own: for what it
    // still has to let go of.
    std::vector<Input> releases;
    std::set<int> held_before;  // Modifiers it needs, which were down already.
  };

  InputStep Go(EngineViewId view, const GoTo& go);
  InputStep Strike(const MouseStroke& stroke) const;
  InputStep TakeRest(Rest rest);

  void StartNext();
  void Begin();
  // Goes on until there is something to wait for.
  void Advance();
  // False if the operation now waits, or has ended.
  bool TakeStep();
  void Send(const SendIt& send);
  // |input| as it is with what the caller holds, or nothing if a keyboard would
  // send nothing.
  std::optional<Input> AsHeld(Operation& operation, const Input& input) const;
  // The page may still get a key or button whose receipt is late, so it is
  // released like any other.
  void NoteUnconfirmedHold();
  // The page that |running_| works on has opened a dialog.
  void EndForDialog();
  // What was sent last gets through, so the pointer is there.
  void NotePointer();
  void Finish(std::optional<InputError> error, const std::string& detail = "");
  void Complete(const Operation& operation, const InputResult& result);

  void StartPause(const AskAgain& later);
  void StopPause();
  void PausePassed(uint64_t number, const std::function<void()>& quiet);

  void StartLimit();
  void StopLimit();
  void LimitPassed(uint64_t number);

  bool Holds(EngineViewId view,
             const std::string& caller,
             const Input& input) const;
  uint32_t HeldBy(EngineViewId view, const std::string& caller) const;
  // With what |caller| holds there.
  Input WithHeld(EngineViewId view,
                 const std::string& caller,
                 Input input) const;
  void NoteHolds(Operation& operation);
  bool IsExcluded(const Operation& operation) const;
  // Ends with |error| those that wait and for which |ends| is true.
  void DropWaiting(const std::function<bool(const Operation&)>& ends,
                   InputError error);
  // Forgets the holds that |releases| are for.
  void DropHolds(EngineViewId view,
                 const std::string& caller,
                 const std::vector<Input>& releases);
  // Puts the releases of all holds for which |ends| is true in front of
  // everything else.
  void ReleaseHoldsIf(const std::function<bool(const Hold&)>& ends);
  void ReleaseHolds(const std::string& caller);
  void PutReleasesFirst(EngineViewId view,
                        const std::string& caller,
                        const std::vector<Input>& releases);

  const std::shared_ptr<TaskQueue> core_;
  const std::unique_ptr<Host> host_;
  const TaskQueue::Duration limit_;
  SessionPointer pointer_;
  int last_step_ = 0;  // See PointerInput.
  uint64_t last_number_ = 0;
  std::deque<Operation> waiting_;
  bool starting_ = false;
  std::optional<Operation> running_;
  std::optional<TaskQueue::TaskId> timer_;
  std::optional<TaskQueue::TaskId> pause_timer_;
  std::vector<Hold> holds_;  // In the order they went down.
  std::set<std::string> gone_;
  std::function<bool(const std::string&)> excluded_;  // May be null.
  std::set<EngineViewId> suspended_;
  std::map<EngineViewId, uint64_t> focused_;  // The page that has the focus.
};

}  // namespace t1000

#endif  // T1000_INPUT_INPUT_QUEUE_H_
