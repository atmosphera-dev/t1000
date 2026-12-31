// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/input.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <utility>

#include "api/protocol.h"
#include "commands/input_commands.h"
#include "input/web_key.h"

namespace t1000 {
namespace {

// After this long without another step, a text or a scroll is written down.
constexpr std::chrono::seconds kQuiet(1);
constexpr size_t kMaxNoteText = 1000;
// A page that has not read the text of a paste by then does not want it.
constexpr std::chrono::seconds kPasteLimit(2);
// The browser drops a paste if the clipboard changes shortly after the page has
// read it, and does not tell when it is done. That takes it about 10 ms.
constexpr std::chrono::milliseconds kPasteSettles(250);
// How far the pointer may slip during a click, in CSS pixels.
constexpr int kMaxSlip = 3;
// More than any page has, and still far from the limits of an int.
constexpr double kMaxDistance = 1e6;

double LimitDistance(double distance) {
  return std::clamp(distance, -kMaxDistance, kMaxDistance);
}

CommandError BadParameter(const std::string& field, std::string message) {
  return {"bad-parameters", std::move(message), {{"field", field}}};
}

// The text |name| in |parameters|, or |standard| if there is nothing.
std::optional<std::string> TextIn(const Json& parameters,
                                  const char* name,
                                  std::optional<std::string> standard = {}) {
  const auto found = parameters.find(name);
  if (found == parameters.end()) {
    return standard;
  }
  return found->is_string() ? std::optional(found->get<std::string>())
                            : std::nullopt;
}

std::optional<double> NumberIn(const Json& parameters,
                               const char* name,
                               std::optional<double> standard = {}) {
  const auto found = parameters.find(name);
  if (found == parameters.end()) {
    return standard;
  }
  return found->is_number() ? std::optional(found->get<double>())
                            : std::nullopt;
}

using Read = std::variant<LiveAction, CommandError>;

// A position on a picture.
struct Place {
  ViewPoint point;   // On the page, in CSS pixels.
  double scale = 1;  // CSS pixels for each pixel of the picture.
};

std::variant<Place, CommandError> ReadPlace(const Json& parameters,
                                            const FindPicture& find) {
  const auto x = NumberIn(parameters, "x");
  const auto y = NumberIn(parameters, "y");
  if (!x || !y) {
    return BadParameter(x ? "y" : "x", "\"x\" and \"y\" must be numbers.");
  }
  const auto number = NumberIn(parameters, "picture");
  const auto size = number && *number >= 1 && *number < 0x1p53 &&
                            *number == std::floor(*number)
                        ? find(static_cast<uint64_t>(*number))
                        : std::nullopt;
  if (!size) {
    return BadParameter("picture",
                        "\"picture\" must be the number of a picture that was "
                        "sent.");
  }
  // The pointer may leave the picture while a button is down.
  const auto on_page = [](double at, int pixels, int page) {
    return static_cast<int>(
        std::clamp(std::floor(at * page / pixels), 0.0, page - 1.0));
  };
  return Place{{on_page(*x, size->width, size->page_width),
                on_page(*y, size->height, size->page_height)},
               double(size->page_width) / size->width};
}

std::optional<bool> IsDown(const std::optional<std::string>& action) {
  return action == "down" ? std::optional(true)
         : action == "up" ? std::optional(false)
                          : std::nullopt;
}

Read ReadPointer(const Json& parameters, const FindPicture& find) {
  const auto place = ReadPlace(parameters, find);
  if (const auto* const error = std::get_if<CommandError>(&place)) {
    return *error;
  }
  const ViewPoint point = std::get<Place>(place).point;
  const auto action = TextIn(parameters, "action");
  if (action == "move") {
    return TabInput(PointAt{point});
  }
  const auto down = IsDown(action);
  if (!down) {
    return BadParameter("action",
                        "\"action\" must be \"move\", \"down\" or \"up\".");
  }
  HoldButton button;
  button.point = point;
  button.down = *down;
  const auto name = TextIn(parameters, "button", "left");
  if (name == "middle") {
    button.button = MouseButton::kMiddle;
  } else if (name == "right") {
    button.button = MouseButton::kRight;
  } else if (name != "left") {
    return BadParameter("button",
                        "\"button\" must be \"left\", \"middle\" or "
                        "\"right\".");
  }
  const auto clicks = NumberIn(parameters, "clicks", 1);
  if (clicks != 1 && clicks != 2 && clicks != 3) {
    return BadParameter("clicks", "\"clicks\" must be 1, 2 or 3.");
  }
  button.clicks = static_cast<int>(*clicks);
  return TabInput(button);
}

Read ReadWheel(const Json& parameters, const FindPicture& find) {
  const auto right = NumberIn(parameters, "right", 0);
  const auto down = NumberIn(parameters, "down", 0);
  if (!right || !down) {
    return BadParameter(right ? "down" : "right",
                        "\"right\" and \"down\" must be numbers.");
  }
  const auto read = ReadPlace(parameters, find);
  if (const auto* const error = std::get_if<CommandError>(&read)) {
    return *error;
  }
  const Place& place = std::get<Place>(read);
  const auto distance = [&place](double pixels) {
    return LimitDistance(pixels * place.scale);
  };
  return ScrollBy{place.point, distance(*right), distance(*down)};
}

Read ReadKey(const Json& parameters) {
  const auto down = IsDown(TextIn(parameters, "action"));
  if (!down) {
    return BadParameter("action", "\"action\" must be \"down\" or \"up\".");
  }
  const auto key = TextIn(parameters, "key");
  const auto code = TextIn(parameters, "code", "");
  if (!key || !code) {
    return BadParameter(key ? "code" : "key",
                        "\"key\" and \"code\" must be the names that browsers "
                        "use.");
  }
  if (key == "AltGraph") {
    return AltGraph{*down};
  }
  const auto found = KeyFromWeb(*key, *code);
  if (!found) {
    return NoInput();
  }
  return TabInput(KeyEvent{*found, *key, *down, false});
}

Read ReadText(const Json& parameters, bool paste) {
  const auto text = TextIn(parameters, "text");
  if (!text || !IsInputText(*text)) {
    return BadParameter("text", "\"text\" must be a string of at most " +
                                    std::to_string(kMaxInputText) + " bytes.");
  }
  if (text->empty()) {
    return NoInput();
  }
  return paste ? Read(PasteText{*text}) : Read(TabInput(TypeText{*text}));
}

template <typename Input>
Input* As(LiveAction& action) {
  auto* const input = std::get_if<TabInput>(&action);
  return input ? std::get_if<Input>(input) : nullptr;
}

template <typename Input>
const Input* As(const LiveAction& action) {
  const auto* const input = std::get_if<TabInput>(&action);
  return input ? std::get_if<Input>(input) : nullptr;
}

bool IsRelease(const LiveAction& action) {
  const auto* const key = As<KeyEvent>(action);
  const auto* const button = As<HoldButton>(action);
  return (key && !key->down) || (button && !button->down);
}

constexpr uint32_t kCommandKeys = kControlHeld | kAltHeld | kMetaHeld;

bool HoldsCommandKey(const std::map<int, KeyInput>& held) {
  return std::any_of(held.begin(), held.end(), [](const auto& key) {
    return (ModifierOf(key.second) & kCommandKeys) != 0;
  });
}

const char* NameOf(MouseButton button) {
  switch (button) {
    case MouseButton::kLeft:
      return "left";
    case MouseButton::kMiddle:
      return "middle";
    case MouseButton::kRight:
      return "right";
  }
  return "unknown";
}

}  // namespace

std::variant<LiveAction, CommandError> ReadLiveInput(std::string_view method,
                                                     const Json& parameters,
                                                     const FindPicture& find) {
  if (method == "input.pointer") {
    return ReadPointer(parameters, find);
  }
  if (method == "input.wheel") {
    return ReadWheel(parameters, find);
  }
  if (method == "input.key") {
    return ReadKey(parameters);
  }
  return ReadText(parameters, method == "input.paste");
}

bool IsMissed(const LiveAction& action) {
  if (const auto* const key = As<KeyEvent>(action)) {
    return key->down || key->name == " ";
  }
  if (const auto* const alt_graph = std::get_if<AltGraph>(&action)) {
    return alt_graph->down;
  }
  return !As<PointAt>(action) && !std::holds_alternative<NoInput>(action);
}

// For what was not done because of |problem| with something before it.
CommandResult BehindFailed(CommandResult problem) {
  problem.error->message =
      "This was not done, because input that was sent before it failed: " +
      problem.error->message;
  return problem;
}

ApiMessage InputFailed(uint64_t subscription,
                       const CommandError& error,
                       int lost) {
  return ApiNotification("input.failed", {{"subscription", subscription},
                                          {"code", error.code},
                                          {"message", error.message},
                                          {"lost", lost}});
}

void InputNotes::Add(uint64_t period,
                     const std::string& tab,
                     const LiveAction& action) {
  if (period != period_ || tab != tab_) {
    Flush();
    period_ = period;
    tab_ = tab;
  }
  if (const auto* const button = As<HoldButton>(action)) {
    AddPointer(*button);
  } else if (const auto* const wheel = As<TurnWheel>(action)) {
    AddWheel(*wheel);
  } else if (const auto* const key = As<KeyEvent>(action)) {
    AddKey(*key);
  } else if (const auto* const typed = As<TypeText>(action)) {
    AddText(typed->text);
  } else if (const auto* const pasted = std::get_if<PasteText>(&action)) {
    Begin("input.paste");
    details_ = {{"text", pasted->text}};
    Flush();
  }
}

void InputNotes::Flush() {
  if (kind_ == "input.scroll") {
    details_["right"] = std::to_string(right_);
    details_["down"] = std::to_string(down_);
  } else if (kind_ == "input.press" && times_ > 1) {
    details_["times"] = std::to_string(times_);
  }
  if (!kind_.empty()) {
    write_(period_, tab_, std::exchange(kind_, ""),
           std::exchange(details_, {}));
  }
  right_ = down_ = 0;
  times_ = 0;
}

void InputNotes::LetGo() {
  held_.clear();
  pressed_.clear();
}

void InputNotes::AddPointer(const HoldButton& button) {
  if (button.down) {
    Flush();
    pressed_[{tab_, button.button}] = {period_, button.point};
    return;
  }
  const auto found = pressed_.find({tab_, button.button});
  if (found == pressed_.end()) {
    return;
  }
  const ViewPoint from = found->second.point;
  const ViewPoint to = button.point;
  Flush();
  period_ = found->second.period;
  pressed_.erase(found);
  const bool is_drag =
      std::abs(to.x - from.x) > kMaxSlip || std::abs(to.y - from.y) > kMaxSlip;
  Begin(is_drag ? "input.drag" : "input.click");
  details_ = {{"x", std::to_string(from.x)}, {"y", std::to_string(from.y)}};
  if (is_drag) {
    details_["to_x"] = std::to_string(to.x);
    details_["to_y"] = std::to_string(to.y);
  } else if (button.clicks > 1) {
    details_["count"] = std::to_string(button.clicks);
  }
  if (button.button != MouseButton::kLeft) {
    details_["button"] = NameOf(button.button);
  }
  if (const std::string held = Held(); !held.empty()) {
    details_["held"] = held;
  }
  Flush();
}

void InputNotes::AddWheel(const TurnWheel& wheel) {
  Begin("input.scroll");
  right_ += wheel.right;
  down_ += wheel.down;
}

void InputNotes::AddKey(const KeyEvent& key) {
  if (ModifierOf(key.key) != 0) {
    if (key.down) {
      held_[tab_].insert(key.name);
    } else {
      held_[tab_].erase(key.name);
    }
    return;
  }
  if (!key.down) {
    return;
  }
  // "Enter" has a character too, but is no text.
  if (key.types && key.key.character != '\r') {
    return AddText(key.name);
  }
  std::string keys = Held();
  keys += (keys.empty() ? "" : "+") + key.name;
  if (kind_ != "input.press" || details_["keys"] != keys) {
    Flush();
    Begin("input.press");
    details_["keys"] = keys;
  }
  ++times_;
}

void InputNotes::AddText(const std::string& text) {
  Begin("input.type");
  std::string& all = details_["text"];
  all += text;
  if (all.size() >= kMaxNoteText) {
    Flush();
  }
}

void InputNotes::Begin(const std::string& kind) {
  if (kind_ != kind) {
    Flush();
    kind_ = kind;
  }
}

std::string InputNotes::Held() const {
  std::string all;
  const auto found = held_.find(tab_);
  if (found != held_.end()) {
    for (const std::string& name : found->second) {
      all += (all.empty() ? "" : "+") + name;
    }
  }
  return all;
}

LiveInput::LiveInput(const SessionServices& services,
                     const Caller& caller,
                     const std::string& session,
                     std::function<void(ApiMessage)> send)
    : services_(services),
      caller_(caller),
      session_(session),
      send_(std::move(send)),
      notes_([this](uint64_t period,
                    const std::string& tab,
                    const std::string& kind,
                    std::map<std::string, std::string> details) {
        details["by"] = caller_.label;
        details["by_kind"] = "person";
        services_.sharing->Note(session_, period,
                                {kind, tab, std::move(details)});
      }) {}

void LiveInput::Add(uint64_t subscription,
                    const std::string& tab,
                    LiveAction action,
                    CommandDone done,
                    std::optional<uint64_t> document) {
  const uint64_t period = services_.sharing->Period(session_);
  if (!done && !waiting_.empty()) {
    Item& last = waiting_.back();
    if (!last.task && !last.done && last.subscription == subscription &&
        last.period == period && last.document == document) {
      const auto* const move = As<PointAt>(action);
      auto* const earlier_move = As<PointAt>(last.action);
      const auto* const wheel = std::get_if<ScrollBy>(&action);
      auto* const earlier_wheel = std::get_if<ScrollBy>(&last.action);
      if (move && earlier_move) {
        *earlier_move = *move;
        ++last.messages;
        return;
      }
      if (wheel && earlier_wheel) {
        earlier_wheel->point = wheel->point;
        earlier_wheel->right =
            LimitDistance(earlier_wheel->right + wheel->right);
        earlier_wheel->down = LimitDistance(earlier_wheel->down + wheel->down);
        ++last.messages;
        return;
      }
    }
  }
  Item item;
  item.subscription = subscription;
  item.tab = tab;
  item.action = std::move(action);
  item.done = std::move(done);
  item.period = period;
  item.document = document;
  waiting_.push_back(std::move(item));
  Advance();
}

void LiveInput::AddTask(std::function<void()> task, CommandDone refused) {
  Item item;
  item.done = std::move(refused);
  item.task = std::move(task);
  waiting_.push_back(std::move(item));
  Advance();
}

void LiveInput::FlushNotes() {
  notes_.Flush();
}

void LiveInput::ClipboardRead(const std::string& tab) {
  if (tab == pasting_in_) {
    paste_was_read_ = true;
    EndPasteIn(kPasteSettles, true);
  }
}

void LiveInput::LetGoInOrder() {
  AddTask([this] { LetGo(); });
}

void LiveInput::RunTasks() {
  for (const Item& item : std::exchange(waiting_, {})) {
    if (item.task) {
      item.task();
    }
  }
}

void LiveInput::Advance() {
  if (advancing_) {
    return;  // Further up. A long line must not become a deep stack.
  }
  advancing_ = true;
  while (!busy_ && !waiting_.empty() &&
         (pasting_in_.empty() || !WaitsForClipboard(waiting_.front()))) {
    Item item = std::move(waiting_.front());
    waiting_.pop_front();
    if (item.task) {
      RunInLine(item.task);
    } else {
      Start(std::move(item));
    }
  }
  advancing_ = false;
}

void LiveInput::RunInLine(const std::function<void()>& task) {
  const uint64_t before = services_.sharing->Period(session_);
  task();
  const uint64_t after = services_.sharing->Period(session_);
  // The client itself has turned the blindfold on or off, and what is behind
  // that was meant for the time after it.
  for (Item& item : waiting_) {
    if (item.period == before) {
      item.period = after;
    }
  }
}

bool LiveInput::WaitsForClipboard(const Item& item) {
  return item.task || std::holds_alternative<PasteText>(item.action);
}

void LiveInput::EndPasteIn(TaskQueue::Duration time, bool was_read) {
  services_.core->PostDelayed(
      time, [weak = weak_from_this(), paste = pastes_, was_read] {
        const auto input = weak.lock();
        if (input && input->paste_was_read_ == was_read) {
          input->EndPaste(paste);
        }
      });
}

void LiveInput::EndPaste(uint64_t paste) {
  if (paste == pastes_ && !pasting_in_.empty()) {
    pasting_in_.clear();
    Advance();
  }
}

void LiveInput::Start(Item item) {
  // Before Resolve(), which remembers what it has seen.
  if (const auto error = WhyNotNow(item.period)) {
    return Fail(item, DescribeInput({*error, ""}, caller_.kind), true);
  }
  LetGoOfEarlierTurn();
  item.action = Resolve(item);
  if (std::holds_alternative<NoInput>(item.action)) {
    if (item.done) {
      item.done(Succeeded(Json::object()));
    }
    return;
  }
  busy_ = true;
  Send(item, [weak = weak_from_this(), item](const InputResult& result) {
    if (const auto input = weak.lock()) {
      input->Done(item, result);
    }
  });
}

LiveAction LiveInput::Resolve(const Item& item) {
  const std::string& tab = item.tab;
  LiveAction action = item.action;
  if (const auto* const alt_graph = std::get_if<AltGraph>(&action)) {
    held_[tab].alt_graph = alt_graph->down;
    return NoInput();
  }
  if (const auto* const scroll = std::get_if<ScrollBy>(&action)) {
    Held& held = held_[tab];
    if (held.rest_document != item.document) {
      held.rest_document = item.document;
      held.rest_right = held.rest_down = 0;
    }
    held.rest_right += scroll->right;
    held.rest_down += scroll->down;
    TurnWheel wheel;
    wheel.point = scroll->point;
    wheel.is_there = true;
    wheel.right = static_cast<int>(std::trunc(held.rest_right));
    wheel.down = static_cast<int>(std::trunc(held.rest_down));
    held.rest_right -= wheel.right;
    held.rest_down -= wheel.down;
    return wheel.right == 0 && wheel.down == 0 ? LiveAction(NoInput())
                                               : LiveAction(TabInput(wheel));
  }
  if (const auto* const button = As<HoldButton>(action);
      button && button->down) {
    held_[tab].buttons.insert(button->button);
  }
  auto* const key = As<KeyEvent>(action);
  if (!key) {
    return action;
  }
  Held& held = held_[tab];
  if (held.alt_graph && key->key.character > ' ') {
    // The layout made a character with it that no command key belongs to.
    return key->down ? LiveAction(TabInput(TypeText{key->name}))
                     : LiveAction(NoInput());
  }
  if (key->down) {
    held.keys[key->key.native_code] = key->key;
  }
  key->types = key->key.character != 0 && !HoldsCommandKey(held.keys);
  return action;
}

std::optional<InputError> LiveInput::WhyNotNow(uint64_t period) const {
  if (services_.sharing->Check(caller_, session_, SessionUse::kAct)) {
    return InputError::kNotInControl;
  }
  return services_.sharing->Period(session_) == period
             ? std::nullopt
             : std::optional(InputError::kBlindfoldChanged);
}

void LiveInput::Send(const Item& item,
                     const std::function<void(const InputResult&)>& done) {
  if (std::holds_alternative<PasteText>(item.action)) {
    ++pastes_;
    paste_was_read_ = false;
    pasting_in_ = item.tab;  // It may take the text before we hear of the keys.
  }
  // However long the input waits, here or for its page.
  const auto check = [weak = weak_from_this(), period = item.period] {
    const auto input = weak.lock();
    return input ? input->WhyNotNow(period)
                 : std::optional(InputError::kCallerGone);
  };
  services_.manager->Do([only_if = InputConditions{check, item.document},
                         caller = caller_, session = session_, tab = item.tab,
                         action = item.action, done](SessionActions& actions) {
    const std::string name = InputCaller(caller);
    const auto* const paste = std::get_if<PasteText>(&action);
    if (!paste) {
      return actions.SendInputIf(only_if, tab, name, std::get<TabInput>(action),
                                 done);
    }
    if (const auto error = only_if.check()) {
      return done({*error, ""});
    }
    const auto files = actions.FilesOf(session);
    if (!files) {
      return done({InputError::kClosed, ""});
    }
    ClipboardContents contents;
    contents.formats["text/plain"] = paste->text;
    files->WriteClipboard(caller, std::move(contents));
    actions.SendInputIf(only_if, tab, name, PressKeys{"Control+v"}, done);
  });
}

void LiveInput::Done(const Item& item, const InputResult& result) {
  busy_ = false;
  if (std::holds_alternative<PasteText>(item.action)) {
    if (result.error) {
      pasting_in_.clear();
    }
    EndPasteIn(kPasteLimit, false);
  }
  // The person has to do again what a dialog has cut off, also if a part of it
  // got through.
  const auto error =
      result.cut_off ? std::optional(InputError::kDialogOpen) : result.error;
  if (error) {
    // A page that has gone takes nothing with it but this.
    Fail(item, DescribeInput({*error, result.detail}, caller_.kind),
         *error != InputError::kPageChanged);
    return Advance();
  }
  if (IsRelease(item.action)) {
    Released(item.tab, item.action);
  }
  notes_.Add(item.period, item.tab, item.action);
  const uint64_t added = ++notes_added_;
  services_.core->PostDelayed(kQuiet, [weak = weak_from_this(), added] {
    const auto input = weak.lock();
    if (input && input->notes_added_ == added) {
      input->FlushNotes();
    }
  });
  if (item.done) {
    item.done(Succeeded(Json::object()));
  }
  Advance();
}

void LiveInput::Fail(const Item& item,
                     const CommandResult& problem,
                     bool drops_others) {
  // For each subscription. If the page or the tab has gone, nobody misses what
  // is only a move there.
  struct Lost {
    int messages = 0;
    bool is_missed = false;
    bool is_elsewhere = false;  // The problem is that of another tab.
  };
  std::map<uint64_t, Lost> lost;
  const bool is_page_away = !drops_others || problem.error->code == "closed" ||
                            problem.error->code == "dialog-open";
  const auto lose = [&](const Item& one) {
    if (one.done) {
      return one.done(problem);
    }
    Lost& there = lost[one.subscription];
    there.messages += one.messages;
    there.is_elsewhere = one.tab != item.tab;
    there.is_missed |=
        !is_page_away || there.is_elsewhere || IsMissed(one.action);
  };
  lose(item);
  if (drops_others) {
    for (const Item& other : waiting_) {
      if (!other.task) {
        lose(other);
      }
    }
    std::erase_if(waiting_, [](const Item& other) { return !other.task; });
    LetGo();
  } else if (IsRelease(item.action)) {
    LetGo();  // Or it would stay down, and nobody would let go of it again.
  }
  RefuseTasks(problem);
  for (const auto& [subscription, there] : lost) {
    if (there.is_missed) {
      send_(InputFailed(
          subscription,
          there.is_elsewhere ? *BehindFailed(problem).error : *problem.error,
          there.messages));
    }
  }
}

void LiveInput::RefuseTasks(const CommandResult& problem) {
  const CommandResult refusal = BehindFailed(problem);
  for (const Item& item : waiting_) {
    if (item.task && item.done) {
      item.done(refusal);
    }
  }
  std::erase_if(waiting_,
                [](const Item& item) { return item.task && item.done; });
}

void LiveInput::Released(const std::string& tab, const LiveAction& action) {
  Held& held = held_[tab];
  if (const auto* const key = As<KeyEvent>(action)) {
    held.keys.erase(key->key.native_code);
  } else if (const auto* const button = As<HoldButton>(action)) {
    held.buttons.erase(button->button);
  }
}

void LiveInput::LetGo() {
  const bool holds =
      std::any_of(held_.begin(), held_.end(), [](const auto& tab) {
        return !tab.second.keys.empty() || !tab.second.buttons.empty();
      });
  held_.clear();
  if (holds) {
    services_.manager->ReleaseInput(session_, InputCaller(caller_));
  }
  notes_.LetGo();
}

void LiveInput::LetGoOfEarlierTurn() {
  auto turn = services_.sharing->LatestControl(session_);
  if (turn != turn_) {
    turn_ = std::move(turn);
    LetGo();
  }
}

}  // namespace t1000
