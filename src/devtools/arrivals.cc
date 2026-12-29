// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/arrivals.h"

#include <utility>

#include "devtools/fields.h"

namespace t1000 {
namespace {

// How long an event may take after the one before, in milliseconds. The page's
// own time: it does not run while the page is busy.
constexpr int kLongestWay = 300;

// Its place in InputArrivals::Counts.
constexpr size_t kSteps = 5;

// Puts the listeners there, unless they are already. The numbers are those of
// InputArrivals::Counts.
constexpr const char* kInstall = R"js((() => {
  if (globalThis.t1000Input) return t1000Input.seen;
  const kinds = ['keydown', 'keyup', 'pointerdown', 'pointerup', '',
                 'pointermove'];
  const text = 4;
  const seen = [0, 0, 0, 0, 0, 0];
  const waiting = new Set();
  let typed = null;  // What the key that is down is about to put in.
  const count = kind => {
    ++seen[kind];
    for (const check of [...waiting]) check();
  };
  // What the mouse hits when somebody has aimed at an element.
  const noted = new Map();
  let aimed = null;
  const aim = (element, number, presses) => {
    aimed = {element, presses, hits: {clicks: []}};
    noted.set(number, aimed);
  };
  const hits = number => {
    const found = noted.get(number);
    noted.delete(number);
    if (aimed === found) aimed = null;
    return found?.hits;
  };
  const isIn = (node, outer) => {
    while (node && node !== outer) {
      node = node.assignedSlot || node.parentNode || node.host ||
          node.defaultView?.frameElement;
    }
    return !!node;
  };
  const cut = (text, most) =>
      text.length > most ? text.slice(0, most - 3) + '...' : text;
  const nameOf = element => {
    const attributes = ['id', 'class', 'role', 'aria-label'].filter(
        key => element.getAttribute?.(key)).map(
        key => ` ${key}="${cut(element.getAttribute(key), 40)}"`);
    const isPage = /^(html|body)$/.test(element.localName);
    const text = isPage ? '' : cut((element.textContent || '').slice(0, 1000)
        .replace(/\s+/g, ' ').trim(), 60);
    return `<${element.localName}${attributes.join('')}>` +
        (text && ` "${text}"`);
  };
  const noteHit = event => {
    // Whatever presses the button after that is not about this any more.
    if (event.type === 'pointerdown' && --aimed.presses < 0) {
      aimed = null;
      return;
    }
    const target = event.composedPath()[0];
    const hit = {meant: isIn(target, aimed.element), name: nameOf(target)};
    if (event.type === 'pointerdown') {
      aimed.hits.down = hit;
      delete aimed.hits.up;
    } else if (event.type === 'pointerup') {
      aimed.hits.up = hit;
    } else {
      aimed.hits.clicks.push(hit);
    }
  };
  const hear = event => {
    if (!event.isTrusted) return;
    if (aimed && /^(pointerdown|pointerup|click)$/.test(event.type)) {
      noteHit(event);
    }
    if (event.type === 'click') return;
    if (event.type === 'keypress') {
      typed = event.key;
    } else if (event.type === 'beforeinput') {
      if (event.data !== null && event.data !== typed) count(text);
      typed = null;
    } else {
      if (event.type !== 'pointermove') typed = null;
      count(kinds.indexOf(event.type));
    }
  };
  const inside = element => {
    try {
      return element.contentDocument || null;
    } catch {
      return null;
    }
  };
  const known = new WeakSet();
  const watch = page => {
    if (!page || known.has(page)) return;
    known.add(page);
    for (const type of [...kinds, 'keypress', 'beforeinput', 'click']) {
      if (type) page.defaultView.addEventListener(type, hear, true);
    }
    page.addEventListener('load', event => watch(inside(event.target)), true);
    for (const frame of page.querySelectorAll('iframe, frame, object')) {
      watch(inside(frame));
    }
  };
  // Whether keys go to a frame that these listeners cannot reach.
  const isAway = () => {
    let page = document;
    while (page) {
      const element = page.activeElement;
      if (!element || !/^(iframe|frame|object)$/i.test(element.tagName)) {
        return false;
      }
      page = inside(element);
    }
    return true;
  };
  const wait = (expected, limit) => new Promise(done => {
    let timer = 0;
    const end = () => {
      clearTimeout(timer);
      waiting.delete(check);
      done(seen);
    };
    const check = () => {
      // As long as something comes, there may be more.
      clearTimeout(timer);
      timer = setTimeout(end, limit);
      const missing = expected.map((count, kind) => seen[kind] < count);
      const isMouse = missing[2] || missing[3] || missing[5];
      if (!missing.includes(true) || (!isMouse && isAway())) end();
    };
    waiting.add(check);
    check();
  });
  globalThis.t1000Input = {seen, wait, aim, hits};
  watch(document);
  return seen;
})())js";

// The value of a script that was run, or null.
Json ValueOf(const ToolsAnswer& answer) {
  return answer.state == ToolsAnswer::State::kDone &&
                 !answer.result.contains("exceptionDetails")
             ? Inside(answer.result, {"result", "value"})
             : Json();
}

std::optional<InputArrivals::Counts> ReadCounts(const Json& value) {
  constexpr int kMostOfAKind = 1'000'000'000;
  InputArrivals::Counts counts{};
  if (!value.is_array() || value.size() != counts.size()) {
    return std::nullopt;
  }
  for (size_t kind = 0; kind < counts.size(); ++kind) {
    counts[kind] = AsInt(value[kind]);
    if (!value[kind].is_number_integer() || counts[kind] < 0 ||
        counts[kind] > kMostOfAKind) {
      return std::nullopt;
    }
  }
  return counts;
}

std::optional<ClickHits::Hit> ReadHit(const Json& value) {
  if (!value.is_object()) {
    return std::nullopt;
  }
  return ClickHits::Hit{FlagOf(value, "meant"), TextOf(value, "name")};
}

std::optional<ClickHits> ReadHits(const Json& value) {
  if (!value.is_object()) {
    return std::nullopt;
  }
  ClickHits hits;
  hits.down = ReadHit(Inside(value, {"down"}));
  hits.up = ReadHit(Inside(value, {"up"}));
  for (const Json& click : ListOf(value, "clicks")) {
    if (const auto hit = ReadHit(click)) {
      hits.clicks.push_back(*hit);
    }
  }
  return hits;
}

Json Script(const std::string& script, int context) {
  return {{"expression", script},
          {"contextId", context},
          {"awaitPromise", true},
          {"returnByValue", true}};
}

}  // namespace

std::optional<size_t> InputArrivals::KindOf(const Input& input) {
  if (const auto* const key = std::get_if<KeyInput>(&input)) {
    switch (key->kind) {
      case KeyInput::Kind::kDown:
        return 0;
      case KeyInput::Kind::kUp:
        return 1;
      case KeyInput::Kind::kCharacter:
        return std::nullopt;  // Part of the key that is down.
    }
  }
  if (const auto* const pointer = std::get_if<PointerInput>(&input)) {
    switch (pointer->kind) {
      case PointerInput::Kind::kDown:
        return 2;
      case PointerInput::Kind::kUp:
        return 3;
      case PointerInput::Kind::kMove:
        return pointer->step != 0 ? std::optional<size_t>(kSteps)
                                  : std::nullopt;
    }
  }
  return std::holds_alternative<TextInput>(input) ? std::optional<size_t>(4)
                                                  : std::nullopt;
}

InputArrivals::InputArrivals(std::shared_ptr<ToolsChannel> channel)
    : channel_(std::move(channel)) {}

bool InputArrivals::Watch(uint64_t document, std::function<void()> ready) {
  if (document == 0) {
    return false;
  }
  if (document != document_) {
    document_ = document;
    ++round_;
    context_ = 0;
    sent_.clear();
    is_missing_ = false;
    state_ = State::kAsking;
    if (frame_.empty()) {
      FindFrame();
    } else {
      MakeWorld();
    }
  }
  if (state_ == State::kAsking) {
    watchers_.push_back(std::move(ready));
    return true;
  }
  return false;
}

void InputArrivals::GiveUpWatching() {
  if (state_ == State::kAsking) {
    state_ = State::kUseless;  // Unless there is a late answer.
    watchers_.clear();
  }
}

void InputArrivals::FindFrame() {
  Ask("Page.getFrameTree", Json::object(), [this](const ToolsAnswer& answer) {
    frame_ = AsText(Inside(answer.result, {"frameTree", "frame", "id"}));
    if (frame_.empty()) {
      return Settle(State::kUseless);
    }
    MakeWorld();
  });
}

void InputArrivals::MakeWorld() {
  Ask("Page.createIsolatedWorld",
      {{"frameId", frame_}, {"worldName", kToolsWorld}},
      [this](const ToolsAnswer& answer) {
        const int context = IntOf(answer.result, "executionContextId");
        if (context == 0) {
          frame_.clear();  // Looks for it again with the next page.
          return Settle(State::kUseless);
        }
        Install(context);
      });
}

void InputArrivals::Install(int context) {
  Ask("Runtime.evaluate", Script(kInstall, context),
      [this, context](const ToolsAnswer& answer) {
        const auto counts = ReadCounts(ValueOf(answer));
        if (!counts) {
          return Settle(State::kUseless);
        }
        context_ = context;
        expected_ = *counts;
        Settle(State::kWatching);
      });
}

void InputArrivals::Settle(State state) {
  state_ = state;
  for (const auto& ready : std::exchange(watchers_, {})) {
    ready();
  }
}

void InputArrivals::Ask(const std::string& method,
                        Json parameters,
                        std::function<void(const ToolsAnswer&)> then) {
  channel_->Call(method, std::move(parameters),
                 [weak = weak_from_this(), round = round_,
                  then = std::move(then)](const ToolsAnswer& answer) {
                   const auto alive = weak.lock();
                   if (alive && alive->round_ == round) {
                     then(answer);
                   }
                 });
}

void InputArrivals::Sent(uint64_t number,
                         uint64_t document,
                         const Input& input) {
  if (std::holds_alternative<ElementInput>(input)) {
    actions_.insert(number);
  }
  const auto kind = KindOf(input);
  if (kind && state_ == State::kWatching && document == document_) {
    sent_[number] = *kind;
  }
}

void InputArrivals::Receipt(uint64_t number, bool accepted) {
  if (actions_.erase(number) > 0 && accepted) {
    has_acted_ = true;
  }
  const auto sent = sent_.extract(number);
  if (!sent.empty() && accepted) {
    ++expected_[sent.mapped()];
    ++since_[sent.mapped()];
    is_missing_ = true;
    ends_with_move_ = sent.mapped() == kSteps;
  }
}

bool InputArrivals::WhenActionsAreDone(std::function<void()> done) {
  if (!has_acted_ && latest_script_) {
    latest_script_->push_back(std::move(done));
    return true;
  }
  if (!has_acted_) {
    return false;
  }
  RunEmptyScript([done = std::move(done)](bool) { done(); });
  return true;
}

void InputArrivals::WhenDealtWith(std::function<void(bool has_dealt)> done) {
  // It may wait in here, and must not keep this alive then.
  auto run = [weak = weak_from_this(), done = std::move(done)] {
    if (const auto alive = weak.lock()) {
      alive->RunEmptyScript(done);
    } else {
      done(false);
    }
  };
  if (!WhenThere(run)) {
    run();
  }
}

void InputArrivals::RunEmptyScript(std::function<void(bool has_answer)> done) {
  const auto has_answer = std::make_shared<bool>(false);
  const auto script = std::make_shared<Wait>(
      1, [done = std::move(done), has_answer] { done(*has_answer); });
  if (std::exchange(has_acted_, false)) {
    latest_script_ = script;
  }
  channel_->Call(
      "Runtime.evaluate", {{"expression", "0"}},
      [weak = weak_from_this(), script, has_answer](const ToolsAnswer& answer) {
        // A page that is gone refuses. It has dealt with it, too.
        *has_answer = answer.state == ToolsAnswer::State::kDone ||
                      answer.state == ToolsAnswer::State::kRefused;
        const auto alive = weak.lock();
        if (alive && alive->latest_script_ == script) {
          alive->latest_script_ = nullptr;
        }
        for (const auto& call : *script) {
          call();
        }
      });
}

bool InputArrivals::WhenThere(std::function<void()> done) {
  if (!is_missing_ && latest_wait_) {
    latest_wait_->push_back(std::move(done));
    return true;
  }
  if (!is_missing_ || state_ != State::kWatching) {
    return false;
  }
  since_ = {};
  is_missing_ = false;
  latest_wait_ = std::make_shared<Wait>(1, std::move(done));
  Counts expected = expected_;
  if (!ends_with_move_) {
    expected[kSteps] = 0;
  }
  const std::string script = "t1000Input.wait(" + Json(expected).dump() + "," +
                             std::to_string(kLongestWay) + ")";
  channel_->Call("Runtime.evaluate", Script(script, context_),
                 [weak = weak_from_this(), round = round_,
                  wait = latest_wait_](const ToolsAnswer& answer) {
                   const auto alive = weak.lock();
                   // A later one knows better what there should be.
                   const bool is_latest = alive && alive->latest_wait_ == wait;
                   if (is_latest) {
                     alive->latest_wait_ = nullptr;
                   }
                   const auto counts = ReadCounts(ValueOf(answer));
                   if (is_latest && alive->round_ == round && counts) {
                     // Something may have been lost, or a person may have
                     // typed.
                     for (size_t kind = 0; kind < counts->size(); ++kind) {
                       alive->expected_[kind] =
                           (*counts)[kind] + alive->since_[kind];
                     }
                   }
                   for (const auto& call : *wait) {
                     call();
                   }
                 });
  return true;
}

bool InputArrivals::Aim(uint64_t number,
                        ElementPath path,
                        int presses,
                        std::function<void(bool)> done) {
  if (state_ != State::kWatching) {
    return false;
  }
  const std::string group = channel_->NewObjectGroup();
  const auto finish = [channel = channel_, group,
                       done = std::move(done)](bool aims) {
    channel->Call("Runtime.releaseObjectGroup", {{"objectGroup", group}},
                  nullptr);
    done(aims);
  };
  FindElement(
      channel_, std::move(path), group,
      [channel = channel_, number, presses,
       finish](const ElementInTools& found) {
        if (found.state != ElementInTools::State::kFound) {
          return finish(false);
        }
        channel->Call(
            "Runtime.callFunctionOn",
            {{"functionDeclaration",
              "function(number, presses) { t1000Input.aim(this, number, "
              "presses); return true; }"},
             {"objectId", found.object},
             {"arguments", {{{"value", number}}, {{"value", presses}}}},
             {"returnByValue", true}},
            [finish](const ToolsAnswer& answer) {
              finish(ValueOf(answer) == true);
            });
      },
      context_);
  return true;
}

void InputArrivals::AskForHits(
    uint64_t number,
    std::function<void(std::optional<ClickHits>)> done) {
  channel_->Call(
      "Runtime.evaluate",
      Script("t1000Input.hits(" + std::to_string(number) + ")", context_),
      [done = std::move(done)](const ToolsAnswer& answer) {
        done(ReadHits(ValueOf(answer)));
      });
}

}  // namespace t1000
