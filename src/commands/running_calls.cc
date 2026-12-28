// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/running_calls.h"

namespace t1000 {

uint64_t RunningCalls::Add(std::string tab, Interrupt interrupt) {
  calls_[++last_] = {std::move(tab), std::move(interrupt)};
  return last_;
}

void RunningCalls::DialogOpened(const std::string& tab,
                                const OpenDialog& dialog) const {
  for (const auto& [id, call] : calls_) {
    if (call.first == tab) {
      call.second(dialog);
    }
  }
}

}  // namespace t1000
