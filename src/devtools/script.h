// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_SCRIPT_H_
#define T1000_DEVTOOLS_SCRIPT_H_

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "commands/json.h"
#include "core/task_queue.h"
#include "devtools/channel.h"
#include "devtools/element.h"

namespace t1000 {

struct ScriptOrder {
  // An expression, or statements. These have the value of the last one if that
  // is an expression, as in a console, or return one. Both may use "await", and
  // the element as |element|.
  std::string script;
  std::optional<ElementPath> element;
  size_t most_characters = 20000;  // Of the result, as JSON.
  TaskQueue::Duration limit = std::chrono::seconds(30);
};

struct ScriptResult {
  enum class Outcome {
    kDone,
    kThrew,       // Or cannot be understood. |error| says more.
    kNotJson,     // |error| says why.
    kTooLong,     // It took longer than its limit.
    kStuck,       // The same, and it keeps the page from going on.
    kPageGone,    // The page went elsewhere.
    kRefused,     // By the browser. |error| is its reason.
    kNoElement,   // It is gone.
    kOutOfReach,  // See ElementInTools.
    kEnded,       // The tab has closed, or its developer tools broke.
  };
  Outcome outcome = Outcome::kDone;
  // The value of the script. Nothing if that was undefined, or is in |cut|.
  std::optional<Json> value;
  std::string cut;        // The start of its JSON, if that was too long.
  size_t characters = 0;  // Of all of it.

  std::string error;
  // Where in the script that was, from 1. 0 if not in the script itself.
  int line = 0;
  int column = 0;
  std::string stack;  // Where in the page, too.
};

// Runs a script in the page, among the page's own ones, and calls |done| once.
// The result does not let it begin any more and keeps |done| from being called.
// But nothing can stop a script that runs already.
std::function<void()> RunScript(const std::shared_ptr<TaskQueue>& core,
                                const std::shared_ptr<ToolsChannel>& channel,
                                ScriptOrder order,
                                std::function<void(const ScriptResult&)> done);

}  // namespace t1000

#endif  // T1000_DEVTOOLS_SCRIPT_H_
