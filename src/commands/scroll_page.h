// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_SCROLL_PAGE_H_
#define T1000_COMMANDS_SCROLL_PAGE_H_

#include <functional>

#include "commands/command.h"
#include "commands/session_services.h"
#include "input/input_queue.h"
#include "page/tree.h"

namespace t1000 {

// The distance that the parameters of "page.scroll" ask for.
struct ScrollWish {
  int right = 0;
  int down = 0;
};

// Turns the wheel over the middle of |area| until what scrolls there has gone
// as far as |wish| says, or can go no further. Calls |done| with how it went,
// which has a ScrollReport unless there is an error. If nobody may do that any
// more, |reply| gets the reason instead.
void ScrollPage(const SessionServices& services,
                const CommandCall& call,
                const CommandDone& reply,
                const PageRect& area,
                const ScrollWish& wish,
                std::function<void(const InputResult&)> done);

// What an agent is told of that.
Json DescribeScroll(const ScrollReport& report);

}  // namespace t1000

#endif  // T1000_COMMANDS_SCROLL_PAGE_H_
