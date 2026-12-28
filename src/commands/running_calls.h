// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_RUNNING_CALLS_H_
#define T1000_COMMANDS_RUNNING_CALLS_H_

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>

#include "session/open_dialog.h"

namespace t1000 {

// The calls that are at work in a tab. A page that opens a dialog stands still,
// so none of them would end before somebody answers it. That may be the very
// one who waits for a call. So all of them are told, and end at once.
//
// Used on the core thread only.
class RunningCalls {
 public:
  using Interrupt = std::function<void(const OpenDialog&)>;

  uint64_t Add(std::string tab, Interrupt interrupt);
  void Remove(uint64_t call) { calls_.erase(call); }

  // |interrupt| of each must not end its call before it returns.
  void DialogOpened(const std::string& tab, const OpenDialog& dialog) const;

 private:
  uint64_t last_ = 0;
  std::map<uint64_t, std::pair<std::string, Interrupt>> calls_;
};

}  // namespace t1000

#endif  // T1000_COMMANDS_RUNNING_CALLS_H_
