// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_PAGE_COMMANDS_H_
#define T1000_COMMANDS_PAGE_COMMANDS_H_

#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "commands/registry.h"
#include "commands/session_services.h"
#include "feed/tab_feed.h"
#include "page/tree.h"
#include "session/page_settled.h"
#include "session/types.h"

namespace t1000 {

// Adds "page.read", "page.screenshot" and "tab.resize".
void RegisterPageCommands(CommandRegistry& registry,
                          const SessionServices& services);

// Where the element |ref| shows now, or the whole view for "". Calls |next|
// with it, or answers with the reason why not.
void WithArea(const SessionServices& services,
              const std::string& tab,
              const std::string& ref,
              const CommandDone& reply,
              std::function<void(const PageRect&)> next);

// Reads the page after an action, when it seems to have done what it is going
// to do. |document|: see ReadPageOptions. |action|: see PageSettleOptions.
void ReadSettledPage(const SessionServices& services,
                     const std::string& tab,
                     const Caller& reader,
                     std::function<void(const ReadPageResult&)> done,
                     uint64_t document = 0,
                     std::shared_ptr<const ActionWatch> action = nullptr);

// The parameters of page.read that say how to read, for commands that return
// the page as well.
ReadPageOptions PageOptionsFrom(const Json& parameters);

// {"text"}, and {"changes": true} if that is only what has changed.
CommandResult DescribePage(const ReadPageResult& read);
CommandResult DescribeResize(const ResizeTabResult& resized);

struct ScreenshotOptions {
  bool jpeg = false;
  int max_side = 0;              // In pixels of the image. 0: no limit.
  std::optional<PageRect> part;  // In CSS pixels. Nothing: the whole view.
};

// {"image", "area"}. Takes its time, so not on the core thread.
CommandResult DescribeScreenshot(const FeedPicture& picture,
                                 const ScreenshotOptions& options);

}  // namespace t1000

#endif  // T1000_COMMANDS_PAGE_COMMANDS_H_
