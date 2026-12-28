// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/input_queue.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include "input/keys.h"

namespace t1000 {
namespace {

// Alloy refuses what was meant for the view, page or element as it was before a
// change. Nothing of it has reached the page then.
bool IsOutdated(const std::string& outcome) {
  constexpr std::string_view kOutdated[] = {
      "retired", "rejected:stale-generation", "rejected:stale-node",
      "rejected:retired-frame", "rejected:document-not-ready"};
  return std::find(std::begin(kOutdated), std::end(kOutdated), outcome) !=
         std::end(kOutdated);
}

uint32_t FlagOf(MouseButton button) {
  switch (button) {
    case MouseButton::kLeft:
      return kLeftButtonHeld;
    case MouseButton::kMiddle:
      return kMiddleButtonHeld;
    case MouseButton::kRight:
      return kRightButtonHeld;
  }
  return 0;
}

// Whether both are about the same key or the same button.
bool SameKeyOrButton(const Input& a, const Input& b) {
  if (const auto* const key = std::get_if<KeyInput>(&a)) {
    const auto* const other = std::get_if<KeyInput>(&b);
    return other && other->native_code == key->native_code;
  }
  const auto* const pointer = std::get_if<PointerInput>(&a);
  const auto* const other = std::get_if<PointerInput>(&b);
  return pointer && other && pointer->button == other->button;
}

// Whether one of |inputs| is about the key or button of |input|.
bool IsAmong(const Input& input, const std::vector<Input>& inputs) {
  return std::any_of(inputs.begin(), inputs.end(), [&](const Input& one) {
    return SameKeyOrButton(one, input);
  });
}

// What lets go of the key or button that |input| presses, if it does.
std::optional<Input> ReleaseOf(const Input& input) {
  if (const auto* const key = std::get_if<KeyInput>(&input);
      key && key->kind == KeyInput::Kind::kDown) {
    KeyInput release = *key;
    release.kind = KeyInput::Kind::kUp;
    release.held = 0;
    return release;
  }
  if (const auto* const pointer = std::get_if<PointerInput>(&input);
      pointer && pointer->kind == PointerInput::Kind::kDown) {
    PointerInput release = *pointer;
    release.kind = PointerInput::Kind::kUp;
    release.held = 0;
    return release;
  }
  return std::nullopt;
}

bool IsRelease(const Input& input) {
  const auto* const key = std::get_if<KeyInput>(&input);
  const auto* const pointer = std::get_if<PointerInput>(&input);
  return (key && key->kind == KeyInput::Kind::kUp) ||
         (pointer && pointer->kind == PointerInput::Kind::kUp);
}

}  // namespace

std::vector<InputStep> MakeSteps(const std::vector<Input>& inputs) {
  std::vector<InputStep> steps;
  for (const Input& input : inputs) {
    steps.push_back([input] { return SendIt{input}; });
  }
  return steps;
}

InputStep OnlyWhile(InputCheck check, InputStep step) {
  return [check = std::move(check), step = std::move(step)]() -> StepResult {
    const auto error = check();
    return error ? InputResult{*error, ""} : step();
  };
}

InputQueue::InputQueue(std::shared_ptr<TaskQueue> core,
                       std::unique_ptr<Host> host,
                       TaskQueue::Duration limit,
                       const PointerOptions& pointer)
    : core_(std::move(core)),
      host_(std::move(host)),
      limit_(limit),
      pointer_(pointer) {}

std::vector<InputStep> InputQueue::StepsFor(EngineViewId view,
                                            const Motions& motions) {
  std::vector<InputStep> steps;
  for (const Motion& motion : motions) {
    if (const auto* const go = std::get_if<GoTo>(&motion)) {
      steps.push_back(Go(view, *go));
    } else if (const auto* const stroke = std::get_if<MouseStroke>(&motion)) {
      steps.push_back(Strike(*stroke));
    } else if (const auto* const rest = std::get_if<Rest>(&motion)) {
      steps.push_back(TakeRest(*rest));
    } else {
      steps.push_back([input = *InputIn(motion)] { return SendIt{input}; });
    }
  }
  return steps;
}

// The queue asks a step only while it is there itself, so all of these may use
// it.

InputStep InputQueue::Go(EngineViewId view, const GoTo& go) {
  struct Progress {
    // Empty until it is the turn of this.
    std::vector<SessionPointer::Step> way;
    size_t next = 0;
    std::optional<TaskQueue::TimePoint> due;  // The next step.
  };
  return [this, view, go,
          progress = std::make_shared<Progress>()]() -> StepResult {
    auto& [way, next, due] = *progress;
    if (way.empty()) {
      way = pointer_.WayTo(go, host_->SizeOf(view));
    }
    const auto& step = way[next];
    const TaskQueue::TimePoint now = core_->Now();
    if (!due) {
      due = now + step.pause;
    }
    if (now < *due) {
      return AskAgain{InputError::kNoAnswer, *due - now};
    }
    PointerInput move;
    move.x = step.point.x;
    move.y = step.point.y;
    move.step = last_step_ == 1 ? 2 : 1;
    return SendIt{move, 0, next + 1 < way.size(),
                  [this, progress, number = move.step] {
                    last_step_ = number;
                    ++progress->next;
                    progress->due.reset();
                  }};
  };
}

InputStep InputQueue::Strike(const MouseStroke& stroke) const {
  return [this, stroke]() -> StepResult {
    const ViewPoint place = pointer_.place().value_or(ViewPoint());
    return SendIt{PointerInput{
        stroke.down ? PointerInput::Kind::kDown : PointerInput::Kind::kUp,
        place.x, place.y, stroke.button, stroke.clicks, 0}};
  };
}

InputStep InputQueue::TakeRest(Rest rest) {
  return [this, rest,
          end = std::make_shared<std::optional<TaskQueue::TimePoint>>()]()
             -> StepResult {
    const TaskQueue::TimePoint now = core_->Now();
    if (!*end) {
      const TaskQueue::Duration length = pointer_.RestFor(rest);
      if (rest != Rest::kBeforeClick) {
        running_->rests.push_back(length);
      }
      *end = now + length;
    }
    if (now >= **end) {
      return NothingToDo();
    }
    return AskAgain{InputError::kNoAnswer, **end - now};
  };
}

void InputQueue::Add(EngineViewId view,
                     const std::string& caller,
                     std::vector<InputStep> steps,
                     Done done) {
  Operation operation;
  operation.view = view;
  operation.caller = caller;
  operation.steps = std::move(steps);
  operation.done = std::move(done);
  if (IsExcluded(operation)) {
    return Complete(operation, {InputError::kExcluded, ""});
  }
  if (suspended_.contains(view)) {
    return Complete(operation, {InputError::kDialogOpen, ""});
  }
  waiting_.push_back(std::move(operation));
  StartNext();
}

void InputQueue::ReleaseCaller(const std::string& caller) {
  DropWaiting(
      [&caller](const Operation& operation) {
        return operation.done && operation.caller == caller;
      },
      InputError::kCallerGone);
  if (running_ && running_->done && running_->caller == caller) {
    gone_.insert(caller);  // Once it has ended.
    return;
  }
  ReleaseHolds(caller);
  StartNext();
}

void InputQueue::Exclude(std::function<bool(const std::string&)> excluded) {
  excluded_ = std::move(excluded);
  DropWaiting(
      [this](const Operation& operation) { return IsExcluded(operation); },
      InputError::kExcluded);
  if (running_ && IsExcluded(*running_)) {
    NoteUnconfirmedHold();
  }
  std::set<std::string> holding;
  for (const Hold& hold : holds_) {
    if (excluded_ && excluded_(hold.caller)) {
      holding.insert(hold.caller);
    }
  }
  for (const std::string& caller : holding) {
    ReleaseHolds(caller);
  }
  if (running_ && IsExcluded(*running_)) {
    running_->releases.clear();  // They are among those.
    Finish(InputError::kExcluded);
  } else {
    StartNext();
  }
}

void InputQueue::Suspend(EngineViewId view) {
  suspended_.insert(view);
  DropWaiting(
      [view](const Operation& operation) {
        return operation.done && operation.view == view;
      },
      InputError::kDialogOpen);
  if (running_ && running_->view == view) {
    EndForDialog();
  }
  // Also what the page may get a second time, because it is on its way.
  ReleaseHoldsIf([view](const Hold& hold) { return hold.view == view; });
  StartNext();
}

void InputQueue::EndForDialog() {
  if (!running_->done) {  // It lets go of something, and does so again.
    Operation release = *std::exchange(running_, std::nullopt);
    StopLimit();
    StopPause();
    release.receipt = 0;
    release.outdated = false;
    waiting_.push_front(std::move(release));
    return;
  }
  NoteUnconfirmedHold();
  if (running_->receipt != 0 &&
      !std::holds_alternative<FocusInput>(running_->sent)) {
    // The page gets it, now or after the dialog.
    NotePointer();
    running_->has_sent = true;
    if (!running_->more) {
      ++running_->next;
    }
  }
  const Operation operation = *std::exchange(running_, std::nullopt);
  StopLimit();
  StopPause();
  if (gone_.erase(operation.caller) > 0) {
    ReleaseHolds(operation.caller);
  }
  InputResult result;
  if (!operation.has_sent) {
    result.error = InputError::kDialogOpen;
  }
  result.rests = operation.rests;
  result.cut_off = operation.next < operation.steps.size();
  Complete(operation, result);
}

void InputQueue::Resume(EngineViewId view) {
  if (suspended_.erase(view) > 0) {
    StartNext();
  }
}

void InputQueue::Drawn(EngineViewId view, uint64_t document) {
  if (running_ && running_->view == view && !running_->drawn &&
      running_->document == document) {
    running_->drawn = true;
    StartLimit();
    Advance();
  }
}

void InputQueue::Changed(EngineViewId view) {
  if (running_ && running_->view == view) {
    running_->news = true;
    Advance();
  }
}

void InputQueue::Receipt(EngineViewId view,
                         uint64_t number,
                         const std::string& outcome) {
  if (!running_ || running_->view != view || running_->receipt != number) {
    return;
  }
  running_->receipt = 0;
  running_->detail = outcome;
  if (outcome == kInputAccepted) {
    NoteHolds(*running_);
    NotePointer();
    if (std::holds_alternative<FocusInput>(running_->sent)) {
      focused_[view] = running_->document;
    } else if (!running_->more) {
      ++running_->next;
    }
    running_->has_sent |= !std::holds_alternative<FocusInput>(running_->sent);
    StartLimit();
  } else if (IsOutdated(outcome)) {
    running_->outdated = true;
  } else {
    return Finish(InputError::kRefused, outcome);
  }
  Advance();
}

void InputQueue::EndView(EngineViewId view) {
  DropWaiting(
      [view](const Operation& operation) { return operation.view == view; },
      InputError::kClosed);
  std::erase_if(holds_, [view](const Hold& hold) { return hold.view == view; });
  focused_.erase(view);
  suspended_.erase(view);
  if (running_ && running_->view == view) {
    running_->releases.clear();
    Finish(InputError::kClosed);
  }
}

void InputQueue::End() {
  holds_.clear();
  for (const Operation& operation : std::exchange(waiting_, {})) {
    Complete(operation, {InputError::kClosed, ""});
  }
  if (running_) {
    running_->releases.clear();
    Finish(InputError::kClosed);
  }
}

void InputQueue::StartNext() {
  if (starting_) {
    return;  // Further up. A long queue must not become a deep stack.
  }
  starting_ = true;
  while (!running_) {
    const auto next = std::find_if(
        waiting_.begin(), waiting_.end(), [this](const Operation& operation) {
          return !suspended_.contains(operation.view);
        });
    if (next == waiting_.end()) {
      break;
    }
    running_ = std::move(*next);
    waiting_.erase(next);
    Begin();
  }
  starting_ = false;
}

void InputQueue::Begin() {
  running_->number = ++last_number_;
  running_->document = host_->DocumentOf(running_->view);
  StartLimit();
  if (running_->done) {
    running_->otherwise = InputError::kNoPicture;
    host_->AskForPicture(running_->view, running_->document);
  } else {
    running_->drawn = true;
  }
  Advance();
}

void InputQueue::Advance() {
  while (running_ && TakeStep()) {
  }
}

bool InputQueue::TakeStep() {
  Operation& operation = *running_;
  if (operation.receipt != 0) {
    return false;
  }
  if (operation.next == operation.steps.size()) {
    Finish(std::nullopt);
    return false;
  }
  const uint64_t document = host_->DocumentOf(operation.view);
  if (!operation.done) {
    operation.document = document;  // A release is for whatever is there.
  } else if (document != operation.document) {
    Finish(InputError::kPageChanged);
    return false;
  }
  if (!operation.drawn) {
    return false;
  }
  const auto focused = focused_.find(operation.view);
  if (operation.done &&
      (focused == focused_.end() || focused->second != document)) {
    Send({FocusInput()});
    return false;
  }
  const StepResult result = operation.steps[operation.next]();
  if (std::holds_alternative<NothingToDo>(result)) {
    StopPause();
    ++operation.next;
    return true;
  }
  if (const auto* const later = std::get_if<AskAgain>(&result)) {
    operation.otherwise = later->otherwise;
    StartPause(*later);
  } else if (const auto* const failed = std::get_if<InputResult>(&result)) {
    Finish(failed->error, failed->detail);
  } else {
    SendIt send = std::get<SendIt>(result);
    const auto input = AsHeld(operation, send.input);
    if (!input) {
      ++operation.next;
      return true;
    }
    send.input = *input;
    Send(send);
  }
  return false;
}

void InputQueue::Send(const SendIt& send) {
  Operation& operation = *running_;
  const uint64_t geometry =
      send.geometry != 0 ? send.geometry : host_->GeometryOf(operation.view);
  if (operation.outdated && !operation.news &&
      geometry == operation.sent_geometry) {
    operation.otherwise = InputError::kRefused;
    return;  // The same again would not help before we know what has changed.
  }
  StopPause();
  operation.outdated = operation.news = false;
  operation.sent = send.input;
  operation.sent_geometry = geometry;
  operation.more = send.more;
  operation.taken = send.taken;
  operation.otherwise = InputError::kNoAnswer;
  operation.receipt = host_->Send(operation.view, operation.caller,
                                  operation.document, geometry, operation.sent);
  if (operation.receipt == 0) {
    Finish(InputError::kRefused, "not taken");
  }
}

void InputQueue::NoteUnconfirmedHold() {
  if (running_->receipt != 0 && ReleaseOf(running_->sent)) {
    NoteHolds(*running_);
  }
}

void InputQueue::NotePointer() {
  pointer_.Note(running_->sent);
  if (const auto taken = std::exchange(running_->taken, nullptr)) {
    taken();
  }
}

bool InputQueue::IsExcluded(const Operation& operation) const {
  // Releases always get through.
  return operation.done && excluded_ && excluded_(operation.caller);
}

void InputQueue::DropWaiting(const std::function<bool(const Operation&)>& ends,
                             InputError error) {
  std::deque<Operation> kept;
  for (Operation& operation : std::exchange(waiting_, {})) {
    if (ends(operation)) {
      Complete(operation, {error, ""});
    } else {
      kept.push_back(std::move(operation));
    }
  }
  waiting_ = std::move(kept);
}

void InputQueue::Finish(std::optional<InputError> error,
                        const std::string& detail) {
  const Operation operation = *std::exchange(running_, std::nullopt);
  StopLimit();
  StopPause();
  if (!operation.done) {
    // Trying again would not help, so it no longer counts as held either way.
    DropHolds(operation.view, operation.caller, operation.releases);
  } else if (error) {
    PutReleasesFirst(operation.view, operation.caller, operation.releases);
  }
  if (operation.done && gone_.erase(operation.caller) > 0) {
    ReleaseHolds(operation.caller);
  }
  Complete(operation, {error, detail, operation.rests});
  StartNext();
}

void InputQueue::Complete(const Operation& operation,
                          const InputResult& result) {
  if (operation.done) {
    core_->Post([done = operation.done, result] { done(result); });
  }
}

void InputQueue::StartPause(const AskAgain& later) {
  if (later.restart) {
    StopPause();
  }
  if (later.pause == TaskQueue::Duration::zero() || pause_timer_) {
    return;
  }
  pause_timer_ = core_->PostDelayed(
      later.pause, [weak = weak_from_this(), number = running_->number,
                    quiet = later.quiet] {
        if (const auto queue = weak.lock()) {
          queue->PausePassed(number, quiet);
        }
      });
}

void InputQueue::StopPause() {
  if (pause_timer_) {
    core_->Cancel(*pause_timer_);
    pause_timer_.reset();
  }
}

void InputQueue::PausePassed(uint64_t number,
                             const std::function<void()>& quiet) {
  if (running_ && running_->number == number) {
    pause_timer_.reset();
    if (quiet) {
      quiet();
    }
    Advance();
  }
}

void InputQueue::StartLimit() {
  StopLimit();
  timer_ = core_->PostDelayed(
      limit_, [weak = weak_from_this(), number = running_->number] {
        if (const auto queue = weak.lock()) {
          queue->LimitPassed(number);
        }
      });
}

void InputQueue::StopLimit() {
  if (timer_) {
    core_->Cancel(*timer_);
    timer_.reset();
  }
}

void InputQueue::LimitPassed(uint64_t number) {
  if (running_ && running_->number == number) {
    timer_.reset();
    NoteUnconfirmedHold();
    Finish(running_->otherwise,
           running_->otherwise == InputError::kRefused ? running_->detail : "");
  }
}

std::optional<Input> InputQueue::AsHeld(Operation& operation,
                                        const Input& input) const {
  const auto* const key = std::get_if<KeyInput>(&input);
  if (key && ModifierOf(*key) != 0) {
    // One that is down already stays down after this operation.
    if (key->kind == KeyInput::Kind::kDown &&
        Holds(operation.view, operation.caller, input)) {
      operation.held_before.insert(key->native_code);
      return std::nullopt;
    }
    if (key->kind == KeyInput::Kind::kUp &&
        operation.held_before.erase(key->native_code) > 0) {
      return std::nullopt;
    }
  }
  const Input held = WithHeld(operation.view, operation.caller, input);
  if (const auto* const pressed = std::get_if<KeyInput>(&held)) {
    return WhileHeld(*pressed);
  }
  return held;
}

bool InputQueue::Holds(EngineViewId view,
                       const std::string& caller,
                       const Input& input) const {
  return std::any_of(holds_.begin(), holds_.end(), [&](const Hold& hold) {
    return hold.view == view && hold.caller == caller &&
           SameKeyOrButton(hold.release, input);
  });
}

uint32_t InputQueue::HeldBy(EngineViewId view,
                            const std::string& caller) const {
  uint32_t held = 0;
  for (const Hold& hold : holds_) {
    if (hold.view != view || hold.caller != caller) {
      continue;
    }
    if (const auto* const key = std::get_if<KeyInput>(&hold.release)) {
      held |= ModifierOf(*key);
    } else {
      held |= FlagOf(std::get<PointerInput>(hold.release).button);
    }
  }
  return held;
}

Input InputQueue::WithHeld(EngineViewId view,
                           const std::string& caller,
                           Input input) const {
  const uint32_t held = HeldBy(view, caller);
  if (auto* const pointer = std::get_if<PointerInput>(&input)) {
    const uint32_t button = FlagOf(pointer->button);
    pointer->held = pointer->kind == PointerInput::Kind::kDown ? held | button
                    : pointer->kind == PointerInput::Kind::kUp ? held & ~button
                                                               : held;
  } else if (auto* const wheel = std::get_if<WheelInput>(&input)) {
    wheel->held = held;
  } else if (auto* const key = std::get_if<KeyInput>(&input)) {
    const uint32_t modifier = ModifierOf(*key);
    key->held =
        key->kind == KeyInput::Kind::kUp ? held & ~modifier : held | modifier;
  }
  return input;
}

void InputQueue::NoteHolds(Operation& operation) {
  const Input& sent = operation.sent;
  const auto is_ours = [&](const Hold& hold) {
    return hold.view == operation.view && hold.caller == operation.caller;
  };
  const bool is_release = IsRelease(sent);
  const auto release = ReleaseOf(sent);
  if (is_release || release) {
    std::erase_if(holds_, [&](const Hold& hold) {
      return is_ours(hold) && SameKeyOrButton(hold.release, sent);
    });
    std::erase_if(operation.releases, [&](const Input& input) {
      return SameKeyOrButton(input, sent);
    });
  }
  if (release) {
    holds_.push_back({operation.view, operation.caller, *release});
    operation.releases.push_back(*release);
  }
  // A button is released where the pointer is.
  const auto* const moved = std::get_if<PointerInput>(&sent);
  if (!moved) {
    return;
  }
  const auto follow = [moved](Input& input) {
    if (auto* const pointer = std::get_if<PointerInput>(&input)) {
      pointer->x = moved->x;
      pointer->y = moved->y;
    }
  };
  for (Hold& hold : holds_) {
    if (is_ours(hold)) {
      follow(hold.release);
    }
  }
  std::for_each(operation.releases.begin(), operation.releases.end(), follow);
}

void InputQueue::ReleaseHoldsIf(const std::function<bool(const Hold&)>& ends) {
  std::map<std::pair<EngineViewId, std::string>, std::vector<Input>> releases;
  for (const Hold& hold : holds_) {
    if (!hold.releasing && ends(hold)) {
      releases[{hold.view, hold.caller}].push_back(hold.release);
    }
  }
  for (const auto& [holder, inputs] : releases) {
    PutReleasesFirst(holder.first, holder.second, inputs);
  }
}

void InputQueue::ReleaseHolds(const std::string& caller) {
  ReleaseHoldsIf([&caller](const Hold& hold) { return hold.caller == caller; });
}

void InputQueue::DropHolds(EngineViewId view,
                           const std::string& caller,
                           const std::vector<Input>& releases) {
  std::erase_if(holds_, [&](const Hold& hold) {
    return hold.view == view && hold.caller == caller &&
           IsAmong(hold.release, releases);
  });
}

void InputQueue::PutReleasesFirst(EngineViewId view,
                                  const std::string& caller,
                                  const std::vector<Input>& releases) {
  if (releases.empty()) {
    return;
  }
  for (Hold& hold : holds_) {
    if (hold.view == view && hold.caller == caller &&
        IsAmong(hold.release, releases)) {
      hold.releasing = true;
    }
  }
  Operation operation;
  operation.view = view;
  operation.caller = caller;
  operation.releases = releases;
  // What went down last comes up first.
  operation.steps = MakeSteps({releases.rbegin(), releases.rend()});
  waiting_.push_front(std::move(operation));
}

}  // namespace t1000
