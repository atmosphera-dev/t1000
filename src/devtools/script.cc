// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/script.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <limits>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "core/utf8.h"
#include "devtools/fields.h"
#include "devtools/inbox.h"
#include "devtools/last_expression.h"

namespace t1000 {
namespace {

using Outcome = ScriptResult::Outcome;

// Takes the script as a function, so that it sees none of these names. What
// JSON does not know becomes text. A long result must not even leave the page:
// one message may only have 64 MiB.
constexpr const char* kStart = R"js((script => async (element, limit) => {
  const show = (key, item) => {
    if (['bigint', 'symbol', 'function'].includes(typeof item)) {
      return String(item).slice(0, 200);
    }
    if (item === null || typeof item !== 'object') return item;
    if (typeof item.nodeType === 'number' && item.nodeName) {
      return (item.outerHTML || item.nodeValue || item.nodeName).slice(0, 200);
    }
    if (item instanceof Error) return String(item);
    const isList = [Map, Set, NodeList, HTMLCollection].some(
        kind => item instanceof kind);
    return isList ? [...item] : item;
  };
  // Neither must an error be longer than a message. The page has made it, so
  // any part of it may be, and may fail. So it goes the way of a result.
  const most = 1000;
  const describe = error => {
    try {
      const stack = error?.stack;
      if (typeof stack === 'string') {
        const places = stack.indexOf('\n    at ');
        return places < 0 ? stack.slice(0, most) :
            stack.slice(0, places).slice(0, most) +
            stack.slice(places, places + 9 * most);
      }
      const text = JSON.stringify(error, show) ?? String(error);
      return text.slice(0, most);
    } catch {
      return 'something that cannot be shown';
    }
  };
  let value;
  try {
    value = await script(element);
  } catch (error) {
    return {thrown: describe(error)};
  }
  try {
    const text = JSON.stringify(value, show);
    return text === undefined ? {} :
        {json: text.slice(0, limit), length: text.length};
  } catch (error) {
    return {problem: describe(error).split('\n')[0]};
  }
})(async element => )js";

constexpr const char* kSource = "page.run";  // In stacks.

// The script as a function of an element and the most characters of the
// result.
std::string FunctionOf(const std::string& script, bool is_expression) {
  return kStart + std::string(is_expression ? "(\n" : "{\n") + script +
         (is_expression ? "\n)" : "\n}") + ")\n//# sourceURL=" + kSource + "\n";
}

// Goes in front of the last expression of a script, which has to be in
// brackets: it may begin on another line than its first word.
constexpr std::string_view kReturn = "return (";

// A script as it runs.
struct Prepared {
  std::string script;
  bool is_expression = false;
  // Where kReturn is, from 1. It has no place in what we tell.
  int line = 0;
  int column = 0;
};

Prepared WithReturn(const std::string& script, const LastStatement& last) {
  Prepared prepared;
  const std::string before = script.substr(0, last.start);
  prepared.script = before + std::string(kReturn) +
                    script.substr(last.start, last.end - last.start) + "\n)";
  prepared.line =
      static_cast<int>(std::count(before.begin(), before.end(), '\n')) + 1;
  // The browser counts in UTF-16.
  prepared.column =
      static_cast<int>(CountUtf16(before.substr(before.rfind('\n') + 1))) + 1;
  return prepared;
}

// |column| of |line| in the script as somebody gave it.
int ColumnIn(const Prepared& prepared, int line, int column) {
  const int more = static_cast<int>(kReturn.size());
  return line == prepared.line && column >= prepared.column + more
             ? column - more
             : column;
}

// How many lines are before those of the script.
int LinesBefore() {
  const std::string start = kStart;
  return static_cast<int>(std::count(start.begin(), start.end(), '\n')) + 1;
}

int CountLines(const std::string& script) {
  return static_cast<int>(std::count(script.begin(), script.end(), '\n')) + 1;
}

struct ScriptStack {
  std::string text;
  // The first place in the script itself. 0 if there is none.
  int line = 0;
  int column = 0;
};

// The digits at |place| in |text|, behind which it is then. The largest number
// there is if they are more.
int TakeNumber(const std::string& text, size_t& place) {
  int number = 0;
  const auto read =
      std::from_chars(text.data() + place, text.data() + text.size(), number);
  place = static_cast<size_t>(read.ptr - text.data());
  return read.ec == std::errc::result_out_of_range
             ? std::numeric_limits<int>::max()
             : number;
}

// Where a line of a stack names a place in our function, like "page.run:7:3".
struct PlaceInLine {
  size_t start = 0;
  size_t end = 0;
  int line = 0;
  int column = 0;
};

std::optional<PlaceInLine> FindPlace(const std::string& text) {
  const std::string name = std::string(kSource) + ":";
  const auto is_digit = [&text](size_t place) {
    return place < text.size() && text[place] >= '0' && text[place] <= '9';
  };
  for (size_t start = text.find(name); start != std::string::npos;
       start = text.find(name, start + 1)) {
    PlaceInLine found;
    found.start = start;
    found.end = start + name.size();
    if (start == 0 || (text[start - 1] != ' ' && text[start - 1] != '(') ||
        !is_digit(found.end)) {
      continue;
    }
    found.line = TakeNumber(text, found.end);
    if (found.end >= text.size() || text[found.end] != ':' ||
        !is_digit(found.end + 1)) {
      continue;
    }
    ++found.end;
    found.column = TakeNumber(text, found.end);
    return found;
  }
  return std::nullopt;
}

// |stack| without what is ours. The page may have made it, with any numbers.
ScriptStack ReadStack(const std::string& stack, const Prepared& prepared) {
  const int lines = CountLines(prepared.script);
  ScriptStack read;
  size_t start = 0;
  while (start < stack.size()) {
    const size_t end = std::min(stack.find('\n', start), stack.size());
    std::string line = stack.substr(start, end - start);
    start = end + 1;
    if (const auto place = FindPlace(line)) {
      const int number = place->line - LinesBefore();
      if (number < 1 || number > lines) {
        continue;
      }
      const int column = ColumnIn(prepared, number, place->column);
      if (read.line == 0) {
        read.line = number;
        read.column = column;
      }
      line = line.substr(0, place->start) + "script:" + std::to_string(number) +
             ":" + std::to_string(column) + line.substr(place->end);
    }
    read.text += (read.text.empty() ? "" : "\n") + line;
  }
  return read;
}

// What |details|, an "exceptionDetails" of the protocol, say about the script.
ScriptResult ReadError(const Json& details, const Prepared& prepared) {
  ScriptResult result;
  result.outcome = Outcome::kThrew;
  const std::string description =
      AsText(Inside(details, {"exception", "description"}));
  const size_t stack = description.find("\n    at ");
  result.error = description.substr(0, stack);
  if (result.error.empty()) {  // Something else than an error was thrown.
    const Json& value = Inside(details, {"exception", "value"});
    result.error = value.is_null() ? TextOf(details, "text") : ToText(value);
  }
  if (stack != std::string::npos) {
    const ScriptStack read = ReadStack(description.substr(stack + 1), prepared);
    result.stack = read.text;
    result.line = read.line;
    result.column = read.column;
  } else if (details.contains("lineNumber")) {
    // It could not even be read. A missing end is found only behind it.
    const double line = NumberOf(details, "lineNumber") + 1 - LinesBefore();
    if (line >= 1 && line <= CountLines(prepared.script)) {
      result.line = static_cast<int>(line);
      result.column =
          AsInt(std::max(0.0, NumberOf(details, "columnNumber")) + 1);
    }
  }
  return result;
}

ScriptResult ReadValue(const Json& value,
                       const Prepared& prepared,
                       size_t most_characters) {
  if (value.is_object() && value.contains("thrown")) {
    return ReadError({{"exception", {{"description", value["thrown"]}}}},
                     prepared);
  }
  ScriptResult result;
  if (value.contains("problem")) {
    result.outcome = Outcome::kNotJson;
    result.error = TextOf(value, "problem");
    if (result.error.empty()) {
      result.error = "it cannot be turned into JSON";
    }
    return result;
  }
  if (!value.is_object() || !value.contains("json")) {
    return result;
  }
  result.characters = CountOf(value, "length");
  const std::string text = TextOf(value, "json");
  if (result.characters > most_characters) {
    result.cut = text;
    return result;
  }
  result.value = ReadToolsJson(text);
  if (!result.value) {  // The page's JSON.stringify() may be its own.
    result.outcome = Outcome::kNotJson;
    result.error = "it is nested too deeply, or is no JSON";
  }
  return result;
}

ScriptResult WithOutcome(Outcome outcome) {
  ScriptResult result;
  result.outcome = outcome;
  return result;
}

// |reason| is Chromium's.
ScriptResult ReadRefusal(const std::string& reason) {
  for (const char* gone : {"context", "navigated"}) {
    if (reason.find(gone) != std::string::npos) {
      return WithOutcome(Outcome::kPageGone);
    }
  }
  ScriptResult result = WithOutcome(Outcome::kRefused);
  result.error = reason;
  return result;
}

// Lives as long as it waits for an answer or its time limit.
class Runner : public std::enable_shared_from_this<Runner> {
 public:
  Runner(std::shared_ptr<TaskQueue> core,
         std::shared_ptr<ToolsChannel> channel,
         ScriptOrder order,
         std::function<void(const ScriptResult&)> done)
      : core_(std::move(core)),
        channel_(std::move(channel)),
        order_(std::move(order)),
        done_(std::move(done)) {}

  void Start() {
    timer_ = core_->PostDelayed(order_.limit, [self = shared_from_this()] {
      self->timer_.reset();
      self->TakesTooLong();
    });
    if (!order_.element) {
      return Compile();
    }
    group_ = channel_->NewObjectGroup();
    FindElement(channel_, *order_.element, group_,
                [self = shared_from_this()](const ElementInTools& found) {
                  if (!self->done_) {
                    return self->ReleaseElement();  // It came too late.
                  }
                  switch (found.state) {
                    case ElementInTools::State::kFound:
                      self->object_ = found.object;
                      return self->Compile();
                    case ElementInTools::State::kGone:
                      return self->Finish(WithOutcome(Outcome::kNoElement));
                    case ElementInTools::State::kOutOfReach:
                      return self->Finish(WithOutcome(Outcome::kOutOfReach));
                    case ElementInTools::State::kEnded:
                      return self->Finish(WithOutcome(Outcome::kEnded));
                  }
                });
  }

  // Nobody may hear of it any more.
  void GiveUp() {
    if (!done_) {
      return;
    }
    if (!kept_.empty()) {
      channel_->Call(
          "Runtime.evaluate",
          {{"expression", "delete globalThis[" + ToText(kept_) + "]"}},
          nullptr);
    }
    done_ = [](const ScriptResult&) {};
    Finish({});
  }

 private:
  void Ask(const std::string& method,
           Json parameters,
           std::function<void(Runner&, const Json&)> next) {
    if (!done_) {
      return;
    }
    command_ =
        channel_->Call(method, std::move(parameters),
                       [self = shared_from_this(),
                        next = std::move(next)](const ToolsAnswer& answer) {
                         switch (answer.state) {
                           case ToolsAnswer::State::kDone:
                             return next(*self, answer.result);
                           case ToolsAnswer::State::kRefused:
                             return self->Finish(ReadRefusal(answer.error));
                           case ToolsAnswer::State::kNotSent:
                           case ToolsAnswer::State::kEnded:
                             return self->Finish(WithOutcome(Outcome::kEnded));
                         }
                       });
  }

  // Calls |next| with what is wrong with |script|, or null. The function is
  // made, but not called. "Runtime.compileScript" would need the domain to be
  // on.
  void Check(const std::string& script,
             bool as_expression,
             std::function<void(Runner&, const Json&)> next) {
    Ask("Runtime.evaluate",
        {{"expression", FunctionOf(script, as_expression)},
         {"returnByValue", true},
         {"silent", true}},
        [next = std::move(next)](Runner& self, const Json& result) {
          next(self, Inside(result, {"exceptionDetails"}));
        });
  }

  // Finds out whether it is an expression or not.
  void Compile() {
    prepared_.script = order_.script;
    Check(order_.script, true, [](Runner& self, const Json& not_expression) {
      if (not_expression.is_null()) {
        self.prepared_.is_expression = true;
        return self.Run();
      }
      self.Check(self.order_.script, false,
                 [](Runner& runner, const Json& error) {
                   if (!error.is_null()) {
                     return runner.Finish(ReadError(error, runner.prepared_));
                   }
                   runner.last_ = FindLastStatements(runner.order_.script);
                   runner.TryLast(0);
                 });
    });
  }

  // Statements have the value of the last one, if that is an expression, unless
  // they return something before.
  void TryLast(size_t index) {
    if (index >= last_.size()) {
      return Run();
    }
    const LastStatement& last = last_[index];
    Check(order_.script.substr(last.start, last.end - last.start), true,
          [index](Runner& self, const Json& not_expression) {
            if (!not_expression.is_null()) {
              return self.TryLast(index + 1);
            }
            self.TryHead(index);
          });
  }

  // Whether what is before it is complete: "for (;;)" is not.
  void TryHead(size_t index) {
    const LastStatement& last = last_[index];
    // This can only follow on the same line if nothing goes on there.
    const char* const next = last.needs_closed_head ? " const t1000 = 0;" : "";
    Check(order_.script.substr(0, last.head) + next, false,
          [index](Runner& self, const Json& not_complete) {
            if (!not_complete.is_null()) {
              return self.TryLast(index + 1);
            }
            self.prepared_ = WithReturn(self.order_.script, self.last_[index]);
            self.Run();
          });
  }

  void Run() {
    const std::string function =
        FunctionOf(prepared_.script, prepared_.is_expression);
    if (object_.empty()) {
      return Evaluate("(" + function + ")(undefined," +
                      std::to_string(order_.most_characters) + ")");
    }
    // Only "Runtime.evaluate" has a time limit, but it takes no element. So the
    // page keeps the script with its element for a moment.
    const std::string name =
        "t1000-" + std::to_string(core_->Now().time_since_epoch().count());
    kept_ = name;
    const std::string keep =
        "(element, limit, name) => { const run = () => (" + function +
        ")(element, limit); try { Object.defineProperty(top, name, {value: "
        "run, configurable: true}); return true; } catch { return false; } }";
    Ask("Runtime.callFunctionOn",
        {{"functionDeclaration", keep},
         {"objectId", object_},
         {"arguments",
          {{{"objectId", object_}},
           {{"value", order_.most_characters}},
           {{"value", name}}}},
         {"returnByValue", true}},
        [name, function](Runner& self, const Json& result) {
          if (!AsFlag(Inside(result, {"result", "value"}))) {
            // A frame of the same site, but not of the same origin.
            return self.RunWithoutLimit(function);
          }
          self.kept_.clear();
          const std::string quoted = ToText(name);
          self.Evaluate("(() => { const run = globalThis[" + quoted +
                        "]; delete globalThis[" + quoted +
                        "]; return run(); })()");
        });
  }

  void Evaluate(const std::string& expression) {
    using Milliseconds = std::chrono::milliseconds;
    Ask("Runtime.evaluate",
        {{"expression", expression},
         {"awaitPromise", true},
         {"returnByValue", true},
         {"timeout",
          std::chrono::duration_cast<Milliseconds>(order_.limit).count()}},
        &Runner::Returned);
  }

  void RunWithoutLimit(const std::string& function) {
    Ask("Runtime.callFunctionOn",
        {{"functionDeclaration", function},
         {"objectId", object_},
         {"arguments",
          {{{"objectId", object_}}, {{"value", order_.most_characters}}}},
         {"awaitPromise", true},
         {"returnByValue", true}},
        &Runner::Returned);
  }

  void Returned(const Json& result) {
    const auto error = result.find("exceptionDetails");
    Finish(error != result.end()
               ? ReadError(*error, prepared_)
               : ReadValue(Inside(result, {"result", "value"}), prepared_,
                           order_.most_characters));
  }

  // The browser has stopped the script if it was busy, unless that began only
  // after it had waited for something. Then nothing can stop it: Chromium
  // refuses "Runtime.terminateExecution" to guests.
  void TakesTooLong() {
    constexpr TaskQueue::Duration kLongestAnswer = std::chrono::seconds(1);
    channel_->Forget(command_);
    timer_ = core_->PostDelayed(kLongestAnswer, [self = shared_from_this()] {
      self->timer_.reset();
      self->Finish(WithOutcome(Outcome::kStuck));
    });
    command_ = channel_->Call("Runtime.evaluate", {{"expression", "0"}},
                              [self = shared_from_this()](const ToolsAnswer&) {
                                self->Finish(WithOutcome(Outcome::kTooLong));
                              });
  }

  void Finish(const ScriptResult& result) {
    const auto done = std::exchange(done_, nullptr);
    if (!done) {
      return;
    }
    if (timer_) {
      core_->Cancel(*std::exchange(timer_, std::nullopt));
    }
    channel_->Forget(command_);
    ReleaseElement();
    done(result);
  }

  void ReleaseElement() {
    if (order_.element) {
      channel_->Call("Runtime.releaseObjectGroup", {{"objectGroup", group_}},
                     nullptr);
    }
  }

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<ToolsChannel> channel_;
  const ScriptOrder order_;
  std::function<void(const ScriptResult&)> done_;  // Null once it is over.
  Prepared prepared_;
  std::vector<LastStatement> last_;  // Those to try.
  std::string object_;               // The element.
  std::string group_;                // Of it.
  std::string kept_;  // The name under which the page keeps the script.
  std::optional<TaskQueue::TaskId> timer_;
  ToolsCommandId command_ = 0;
};

}  // namespace

std::function<void()> RunScript(const std::shared_ptr<TaskQueue>& core,
                                const std::shared_ptr<ToolsChannel>& channel,
                                ScriptOrder order,
                                std::function<void(const ScriptResult&)> done) {
  const auto runner = std::make_shared<Runner>(core, channel, std::move(order),
                                               std::move(done));
  runner->Start();
  return [weak = std::weak_ptr(runner)] {
    if (const auto alive = weak.lock()) {
      alive->GiveUp();
    }
  };
}

}  // namespace t1000
