// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_OPTION_H_
#define T1000_DEVTOOLS_OPTION_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "devtools/channel.h"
#include "devtools/element.h"

namespace t1000 {

struct OptionByValue {
  int32_t node = 0;  // Its number in the page's description, or 0.
  // The list is in a frame of another site, so nobody knows whether it has one.
  bool is_out_of_reach = false;
};

// Finds the option of the <select> at |list| that has this |value|, which the
// page's description does not tell. Calls |done| once.
void FindOptionByValue(const std::shared_ptr<ToolsChannel>& channel,
                       ElementPath list,
                       const std::string& value,
                       std::function<void(const OptionByValue&)> done);

// Whether the |option| is chosen now. The page's description may be older than
// what was done last. Calls |done| once, with nothing if the tools cannot tell.
void AskWhetherChosen(const std::shared_ptr<ToolsChannel>& channel,
                      ElementPath option,
                      std::function<void(std::optional<bool>)> done);

}  // namespace t1000

#endif  // T1000_DEVTOOLS_OPTION_H_
