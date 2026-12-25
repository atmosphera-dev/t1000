// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_PRIORITY_H_
#define T1000_RECORDER_PRIORITY_H_

#include <sys/resource.h>
#include <unistd.h>

namespace t1000::recorder {

// Lets the browser go first when the machine is busy. On Linux this is for the
// calling thread and those it starts.
inline void LowerPriority() {
  setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 10);
}

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_PRIORITY_H_
