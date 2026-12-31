// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_OPTION_H_
#define T1000_DEVTOOLS_OPTION_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "devtools/channel.h"
#include "devtools/element.h"

namespace t1000 {

// Finds the option of the <select> at |list| that has this |value|, which the
// page's description does not tell. Calls |done| once with its number there, or
// 0 if there is none or the tools do not reach it.
void FindOptionByValue(const std::shared_ptr<ToolsChannel>& channel,
                       ElementPath list,
                       const std::string& value,
                       std::function<void(int32_t node)> done);

}  // namespace t1000

#endif  // T1000_DEVTOOLS_OPTION_H_
